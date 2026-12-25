/// @file
/// @brief Implementation of configurable-precision `slang::BigFloat` (`sqrt`, `exp`, `ln`, `log`).

#include "slang/bigint/bigfloat.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <numbers>
#include <utility>

namespace slang::bigint {

namespace {

/// @brief Clamps requested precision to a safe minimum of 8 bits.
/// @param prec Requested precision in bits.
/// @return Clamped precision `>= 8`.
constexpr std::size_t clamp_prec(std::size_t prec) noexcept {
  return prec < 8 ? 8 : prec;
}

/// @brief Rounds a non-zero signed BigInt right by `shift > 0` bits under @p mode.
/// @param val Signed integer to shift right.
/// @param shift Number of low bits to discard (`> 0`).
/// @param mode Rounding mode.
/// @return Rounded signed quotient.
BigInt round_shift_right(const BigInt& val, std::size_t shift, RoundingMode mode) {
  const bool neg = val.is_negative();
  const BigInt mag = val.abs();
  BigInt q = mag >> shift;

  // Extract discarded low bits via `(mag & ((1 << shift) - 1))`.
  const BigInt half = BigInt(1) << (shift - 1U);
  const BigInt mask = (BigInt(1) << shift) - BigInt(1);
  const BigInt rem = mag & mask;

  bool round_up = false;
  switch (mode) {
  case RoundingMode::TowardZero:
    round_up = false;
    break;
  case RoundingMode::Up:
    round_up = (!neg && !rem.is_zero());
    break;
  case RoundingMode::Down:
    round_up = (neg && !rem.is_zero());
    break;
  case RoundingMode::NearestEven:
    if (rem > half)
      round_up = true;
    else if (rem == half)
      round_up = q.is_odd();
    break;
  }

  if (round_up)
    q += BigInt(1);
  return neg ? -q : q;
}

/// @brief Raises ten to a power, rounded.
/// @param power The exponent, not negative.
/// @param work_prec Precision in bits.
/// @return `10^power`, wrong by at most `2 * power` units of its last bit.
BigFloat power_of_ten(std::int64_t power, std::size_t work_prec) {
  BigFloat result(1, work_prec);
  BigFloat square(10, work_prec);
  for (; power > 0; power >>= 1U) {
    if (power % 2 != 0)
      result = result * square;
    if (power > 1)
      square = square * square;
  }
  return result;
}

/// @brief Computes `ln(m)` for `m` close to `1` using the textbook `atanh` series: `ln(m) = 2 * (y
///        + y^3/3 + y^5/5 + ...)`, where `y = (m - 1) / (m + 1)`.
/// @param m Positive BigFloat near 1.
/// @param work_prec Working precision in bits (including guard bits).
/// @return `ln(m)` at `work_prec`.
BigFloat ln_near_one_atanh(const BigFloat& m, std::size_t work_prec) {
  const BigFloat one(1, work_prec);
  const BigFloat y = (m - one).checked_div(m + one).value();
  const BigFloat y2 = y * y;

  BigFloat term = y;
  BigFloat sum = y;
  const std::int64_t stop_exp = -static_cast<std::int64_t>(work_prec) - 4;

  for (std::int64_t k = 3;; k += 2) {
    term = term * y2;
    const BigFloat contrib = term.checked_div(BigFloat(k, work_prec)).value();
    if (contrib.is_zero())
      break;
    const std::int64_t msb_exp = contrib.magnitude();
    sum = sum + contrib;
    if (msb_exp < stop_exp)
      break;
  }
  return BigFloat::from_mantissa_exp(sum.mantissa(), sum.exponent() + 1, work_prec);
}

} // namespace

BigFloat::BigFloat(std::size_t precision_bits) noexcept
    : mantissa_(0), prec_(clamp_prec(precision_bits)) {}

BigFloat::BigFloat(BigInt value, std::size_t precision_bits, RoundingMode mode)
    : mantissa_(std::move(value)), prec_(clamp_prec(precision_bits)) {
  normalize(mode);
}

BigFloat::BigFloat(std::int64_t value, std::size_t precision_bits)
    : mantissa_(value), prec_(clamp_prec(precision_bits)) {
  normalize(RoundingMode::NearestEven);
}

BigFloat BigFloat::from_double(double value, std::size_t precision_bits) {
  const std::size_t p = clamp_prec(precision_bits);
  if (value == 0.0 || !std::isfinite(value))
    return BigFloat(p);
  int exp2 = 0;
  const double frac = std::frexp(value, &exp2);                   // |frac| in [0.5, 1.0)
  const auto m = static_cast<std::int64_t>(std::ldexp(frac, 53)); // exact 53-bit integer
  return from_mantissa_exp(BigInt(m), static_cast<std::int64_t>(exp2 - 53), p);
}

BigFloat BigFloat::from_mantissa_exp(BigInt mantissa, std::int64_t exp, std::size_t precision_bits,
                                     RoundingMode mode) {
  BigFloat out(precision_bits);
  out.mantissa_ = std::move(mantissa);
  out.exp_ = exp;
  out.normalize(mode);
  return out;
}

void BigFloat::normalize(RoundingMode mode) {
  if (mantissa_.is_zero()) {
    exp_ = 0;
    return;
  }
  const std::size_t bits = mantissa_.bit_length();
  if (bits > prec_) {
    const std::size_t shift = bits - prec_;
    mantissa_ = round_shift_right(mantissa_, shift, mode);
    exp_ += static_cast<std::int64_t>(shift);
    // Handle rounding carry overflow (e.g. 0b1111 + 1 = 0b10000).
    if (mantissa_.bit_length() > prec_) {
      mantissa_ = mantissa_ >> 1U;
      ++exp_;
    }
  }
}

std::expected<BigFloat, BigIntError> BigFloat::parse(std::string_view text,
                                                     std::size_t precision_bits) {
  if (text.empty())
    return std::unexpected(BigIntError::InvalidFormat);

  const std::size_t p = clamp_prec(precision_bits);
  std::string_view sv = text;
  bool neg = false;
  if (sv.front() == '-' || sv.front() == '+') {
    neg = (sv.front() == '-');
    sv.remove_prefix(1);
  }
  if (sv.empty())
    return std::unexpected(BigIntError::InvalidFormat);

  // Split optional scientific exponent `e`/`E`.
  std::int64_t exp10 = 0;
  if (const std::size_t epos = sv.find_first_of("eE"); epos != std::string_view::npos) {
    auto parsed_exp = BigInt::parse(sv.substr(epos + 1));
    if (!parsed_exp)
      return std::unexpected(BigIntError::InvalidFormat);
    auto e64 = parsed_exp->to_i64();
    if (!e64)
      return std::unexpected(BigIntError::Overflow);
    exp10 = *e64;
    sv = sv.substr(0, epos);
  }

  // Split optional decimal point `.`.
  std::string digits;
  if (const std::size_t dot = sv.find('.'); dot != std::string_view::npos) {
    const std::string_view int_part = sv.substr(0, dot);
    const std::string_view frac_part = sv.substr(dot + 1);
    if (frac_part.contains('.'))
      return std::unexpected(BigIntError::InvalidFormat);
    digits.append(int_part);
    digits.append(frac_part);
    exp10 -= static_cast<std::int64_t>(frac_part.size());
  } else {
    digits.append(sv);
  }

  auto num = BigInt::parse(digits);
  if (!num)
    return std::unexpected(BigIntError::InvalidFormat);
  if (neg)
    *num = -(*num);

  const std::size_t work = p + 32;
  BigFloat base(*num, work);
  if (exp10 == 0)
    return base.with_precision(p);

  const auto ten_pow = BigInt(10).checked_pow(exp10 > 0 ? exp10 : -exp10).value();
  const BigFloat scale(ten_pow, work);
  BigFloat res = exp10 > 0 ? (base * scale) : base.checked_div(scale).value();
  return res.with_precision(p);
}

std::string BigFloat::to_fixed(std::size_t decimals) const {
  // Below half of the last digit: without this, the divisor could have billions of bits.
  if (magnitude() < -4 * static_cast<std::int64_t>(decimals) - 1) {
    const std::string zero = decimals > 0 ? "0." + std::string(decimals, '0') : "0";
    return is_negative() ? "-" + zero : zero;
  }
  BigInt num =
      mantissa_.abs() * BigInt(10).checked_pow(static_cast<std::int64_t>(decimals)).value();
  BigInt den(1);
  if (exp_ >= 0)
    num = num << static_cast<std::size_t>(exp_);
  else
    den = den << static_cast<std::size_t>(-exp_);
  auto divided = num.checked_divmod(den).value();
  BigInt scaled = std::move(divided.quotient);
  const auto half = (divided.remainder << 1U) <=> den;
  if (half > 0 || (half == 0 && scaled.is_odd()))
    scaled += BigInt(1);

  std::string out = scaled.to_string();
  if (out.size() <= decimals)
    out.insert(0, decimals + 1 - out.size(), '0');
  if (decimals > 0)
    out.insert(out.size() - decimals, 1, '.');
  return is_negative() ? "-" + out : out;
}

BigInt BigFloat::scaled_by_ten(std::int64_t power) const {
  // Exact numbers of this size are cheap; beyond it, a rounded power of ten is enough.
  constexpr std::int64_t kExactBits = 1 << 14;
  const std::int64_t size = std::abs(power);
  const std::int64_t bits = std::max(std::abs(exp_), 4 * size);
  if (bits > std::max(kExactBits, 8 * static_cast<std::int64_t>(prec_))) {
    constexpr double kBitsPerDigit = std::numbers::ln10 / std::numbers::ln2;
    const std::int64_t result_bits =
        magnitude() + static_cast<std::int64_t>(static_cast<double>(power) * kBitsPerDigit);
    // The power is wrong by fewer than 2^40 units, which leaves many correct bits to round by.
    const std::size_t work =
        static_cast<std::size_t>(std::max(static_cast<std::int64_t>(prec_), result_bits)) + 96;
    const BigFloat ten = power_of_ten(size, work);
    const BigFloat exact = abs().with_precision(work);
    const BigFloat scaled = power >= 0 ? exact * ten : exact.checked_div(ten).value();
    return scaled.exp_ >= 0
               ? scaled.mantissa_ << static_cast<std::size_t>(scaled.exp_)
               : round_shift_right(scaled.mantissa_, static_cast<std::size_t>(-scaled.exp_),
                                   RoundingMode::NearestEven);
  }

  BigInt num = mantissa_.abs();
  BigInt den(1);
  BigInt& shifted = exp_ >= 0 ? num : den;
  shifted = shifted << static_cast<std::size_t>(std::abs(exp_));
  (power >= 0 ? num : den) *= BigInt(10).checked_pow(size).value();
  auto divided = num.checked_divmod(den).value();
  if ((divided.remainder << 1U) >= den)
    divided.quotient += BigInt(1);
  return std::move(divided.quotient);
}

std::string BigFloat::to_string(std::size_t decimal_digits) const {
  if (is_zero())
    return "0";

  const std::size_t sig_digits =
      decimal_digits > 0
          ? decimal_digits
          : std::max<std::size_t>(
                1, static_cast<std::size_t>(static_cast<double>(prec_) * 0.3010299956639812));

  const bool neg = is_negative();
  const BigInt mag = mantissa_.abs();

  // Estimate base-10 exponent `e10` so `|this| / 10^(e10 - sig_digits)` has ~`sig_digits` digits.
  const std::int64_t bit_exp = exp_ + static_cast<std::int64_t>(mag.bit_length()) - 1;
  const auto approx_e10 =
      static_cast<std::int64_t>(std::floor(static_cast<double>(bit_exp) * 0.3010299956639812));
  std::int64_t scale_pow10 = static_cast<std::int64_t>(sig_digits) - 1 - approx_e10;

  std::string digs = scaled_by_ten(scale_pow10).to_string();
  while (digs.size() > sig_digits) {
    // The estimate was too low. Rounding again from the number itself, not from its digits,
    // rounds only once.
    --scale_pow10;
    digs = scaled_by_ten(scale_pow10).to_string();
  }
  const std::int64_t dec_exp = static_cast<std::int64_t>(digs.size()) - 1 - scale_pow10;
  while (digs.size() > 1 && digs.back() == '0')
    digs.pop_back();

  std::string out;
  if (neg)
    out.push_back('-');

  // Use fixed decimal format for ordinary magnitudes (`-4 <= dec_exp < sig_digits`), otherwise
  // scientific notation `d.dddde+exp`.
  if (dec_exp >= 0 && std::cmp_less(dec_exp, sig_digits)) {
    const std::size_t int_len = static_cast<std::size_t>(dec_exp) + 1;
    if (int_len >= digs.size()) {
      out += digs;
      out.append(int_len - digs.size(), '0');
    } else {
      out += digs.substr(0, int_len);
      out.push_back('.');
      out += digs.substr(int_len);
    }
  } else if (dec_exp < 0 && dec_exp >= -4) {
    out += "0.";
    out.append(static_cast<std::size_t>(-dec_exp - 1), '0');
    out += digs;
  } else {
    out.push_back(digs[0]);
    if (digs.size() > 1) {
      out.push_back('.');
      out += digs.substr(1);
    }
    out.push_back('e');
    if (dec_exp >= 0)
      out.push_back('+');
    out += std::to_string(dec_exp);
  }
  return out;
}

BigFloat BigFloat::abs() const {
  BigFloat copy = *this;
  copy.mantissa_ = copy.mantissa_.abs();
  return copy;
}

BigFloat BigFloat::operator-() const {
  BigFloat copy = *this;
  copy.mantissa_ = -copy.mantissa_;
  return copy;
}

BigFloat BigFloat::with_precision(std::size_t new_prec, RoundingMode mode) const {
  BigFloat copy = *this;
  copy.prec_ = clamp_prec(new_prec);
  copy.normalize(mode);
  return copy;
}

std::int64_t BigFloat::magnitude() const noexcept {
  return is_zero() ? 0 : exp_ + static_cast<std::int64_t>(mantissa_.bit_length());
}

BigFloat operator+(const BigFloat& lhs, const BigFloat& rhs) {
  const std::size_t p = std::max(lhs.prec_, rhs.prec_);
  if (lhs.is_zero())
    return rhs.with_precision(p);
  if (rhs.is_zero())
    return lhs.with_precision(p);

  const std::int64_t min_exp = std::min(lhs.exp_, rhs.exp_);
  const auto lshift = static_cast<std::size_t>(lhs.exp_ - min_exp);
  const auto rshift = static_cast<std::size_t>(rhs.exp_ - min_exp);

  // Avoid huge memory shifts when operands differ by more than `p + 4` bits.
  const std::int64_t lhs_msb = lhs.exp_ + static_cast<std::int64_t>(lhs.mantissa_.bit_length());
  const std::int64_t rhs_msb = rhs.exp_ + static_cast<std::int64_t>(rhs.mantissa_.bit_length());
  const std::int64_t gap = static_cast<std::int64_t>(p) + 4;
  if (lhs_msb - rhs_msb > gap)
    return lhs.with_precision(p);
  if (rhs_msb - lhs_msb > gap)
    return rhs.with_precision(p);

  BigInt sum = (lhs.mantissa_ << lshift) + (rhs.mantissa_ << rshift);
  return BigFloat::from_mantissa_exp(std::move(sum), min_exp, p);
}

BigFloat operator-(const BigFloat& lhs, const BigFloat& rhs) {
  return lhs + (-rhs);
}

BigFloat operator*(const BigFloat& lhs, const BigFloat& rhs) {
  const std::size_t p = std::max(lhs.prec_, rhs.prec_);
  if (lhs.is_zero() || rhs.is_zero())
    return BigFloat(p);
  return BigFloat::from_mantissa_exp(lhs.mantissa_ * rhs.mantissa_, lhs.exp_ + rhs.exp_, p);
}

std::expected<BigFloat, BigIntError> BigFloat::checked_div(const BigFloat& rhs,
                                                           RoundingMode mode) const {
  if (rhs.is_zero())
    return std::unexpected(BigIntError::DivisionByZero);
  const std::size_t p = std::max(prec_, rhs.prec_);
  if (is_zero())
    return BigFloat(p);

  // Shift numerator left so integer quotient has at least `p + 4` bits for exact rounding.
  const std::size_t a_bits = mantissa_.bit_length();
  const std::size_t b_bits = rhs.mantissa_.bit_length();
  const std::size_t need = p + 4;
  const std::size_t shift = (b_bits + need > a_bits) ? (b_bits + need - a_bits) : 0;

  const BigInt shifted_num = mantissa_.abs() << shift;
  auto dm = shifted_num.checked_divmod(rhs.mantissa_.abs()).value();
  BigInt q = std::move(dm.quotient);
  // Preserve sticky bit in LSB when remainder is non-zero.
  if (!dm.remainder.is_zero())
    q = (q << 1U) | BigInt(1);
  else
    q = q << 1U;

  const bool neg = is_negative() != rhs.is_negative();
  if (neg)
    q = -q;

  const std::int64_t res_exp = exp_ - rhs.exp_ - static_cast<std::int64_t>(shift) - 1;
  return from_mantissa_exp(std::move(q), res_exp, p, mode);
}

std::expected<BigFloat, BigIntError> BigFloat::checked_mod(const BigFloat& rhs) const {
  if (rhs.is_zero())
    return std::unexpected(BigIntError::DivisionByZero);
  const std::size_t precision = std::max(prec_, rhs.prec_);
  const BigInt divisor = rhs.mantissa_.abs();
  BigInt rest;
  std::int64_t exp = 0;
  if (exp_ >= rhs.exp_) {
    // The exponents can be far apart, so the power of two is reduced on the way.
    const BigInt power = BigInt(2).checked_pow_mod(BigInt(exp_ - rhs.exp_), divisor).value();
    rest = (mantissa_.abs() * power).checked_mod(divisor).value();
    exp = rhs.exp_;
  } else if (magnitude() < rhs.magnitude()) {
    return with_precision(precision);
  } else {
    const auto shift = static_cast<std::size_t>(rhs.exp_ - exp_);
    rest = mantissa_.abs().checked_mod(divisor << shift).value();
    exp = exp_;
  }
  return from_mantissa_exp(is_negative() ? -rest : std::move(rest), exp, precision);
}

std::expected<BigFloat, BigIntError> BigFloat::checked_sqrt() const {
  if (is_negative())
    return std::unexpected(BigIntError::DomainError);
  if (is_zero())
    return BigFloat(prec_);

  // Exact integer isqrt reduction: shift so `exp` is even and significand has `>= 2*(prec + 4)`
  // bits!
  const std::size_t work_bits = prec_ + 6;
  std::int64_t shift =
      static_cast<std::int64_t>(2 * work_bits) - static_cast<std::int64_t>(mantissa_.bit_length());
  if (shift < 0)
    shift = 0;
  if (((exp_ - shift) & 1LL) != 0LL)
    ++shift;

  const BigInt scaled = mantissa_ << static_cast<std::size_t>(shift);
  BigInt root = scaled.checked_isqrt().value();
  // One more bit says whether the root goes on, so that rounding sees all of it.
  const bool is_exact = root * root == scaled;
  root = (root << 1U) + BigInt(is_exact ? 0 : 1);
  return from_mantissa_exp(std::move(root), (exp_ - shift) / 2 - 1, prec_);
}

BigFloat BigFloat::ln2(std::size_t precision_bits) {
  const std::size_t work = clamp_prec(precision_bits) + 32;
  // ln(2) = atanh_series(2) with y = (2-1)/(2+1) = 1/3 -> converges at ~3.17 bits/term!
  const BigFloat two(2, work);
  return ln_near_one_atanh(two, work).with_precision(clamp_prec(precision_bits));
}

std::expected<BigFloat, BigIntError> BigFloat::checked_ln() const {
  if (is_zero() || is_negative())
    return std::unexpected(BigIntError::DomainError);

  // Step 1: Write `this = m * 2^k` with `m in [0.75, 1.5)`. Just below 1 `k` has to be 0: `-ln(2)`
  // and a number close to `ln(2)` would cancel out.
  const auto bits = static_cast<std::int64_t>(mantissa_.bit_length());
  std::int64_t k = exp_ + bits - 1;
  BigFloat m = from_mantissa_exp(mantissa_, 1 - bits, prec_ + 32);
  if (m >= from_mantissa_exp(BigInt(3), -1, prec_)) {
    ++k;
    m.exp_ -= 1;
  }

  // Close to 1, only the bits behind the ones or zeros at the front count.
  const BigFloat from_one = m - BigFloat(1, m.prec_);
  if (from_one.is_zero())
    return (BigFloat(k, prec_ + 32) * ln2(prec_ + 32)).with_precision(prec_);
  const std::size_t work =
      prec_ + 32 + static_cast<std::size_t>(std::max<std::int64_t>(0, -from_one.magnitude()));
  m = m.with_precision(work);

  // Step 2: Take 4 square roots so `m^(1/16)` is within ~0.04 of 1, making `atanh` converge rapidly
  // in very few iterations while staying completely textbook-simple.
  constexpr int kSqrtHalvings = 4;
  for (int i = 0; i < kSqrtHalvings; ++i)
    m = m.checked_sqrt().value();

  BigFloat ln_m = ln_near_one_atanh(m, work);
  // Undo the 4 square roots: `ln(m_orig) = 16 * ln(m^(1/16))`.
  ln_m = from_mantissa_exp(ln_m.mantissa(), ln_m.exponent() + kSqrtHalvings, work);

  if (k == 0)
    return ln_m.with_precision(prec_);

  const BigFloat k_ln2 = BigFloat(k, work) * ln2(work);
  return (ln_m + k_ln2).with_precision(prec_);
}

std::expected<BigFloat, BigIntError> BigFloat::checked_log2() const {
  if (is_zero() || is_negative())
    return std::unexpected(BigIntError::DomainError);
  const std::size_t work = prec_ + 24;
  auto l = with_precision(work).checked_ln();
  if (!l)
    return std::unexpected(l.error());
  return l->checked_div(ln2(work))->with_precision(prec_);
}

std::expected<BigFloat, BigIntError> BigFloat::checked_log10() const {
  return checked_log(BigFloat(10, prec_ + 24));
}

std::expected<BigFloat, BigIntError> BigFloat::checked_log(const BigFloat& base) const {
  if (is_zero() || is_negative() || base.is_zero() || base.is_negative() ||
      base == BigFloat(1, base.precision())) {
    return std::unexpected(BigIntError::DomainError);
  }
  const std::size_t work = std::max(prec_, base.precision()) + 24;
  auto num = with_precision(work).checked_ln();
  auto den = base.with_precision(work).checked_ln();
  if (!num)
    return std::unexpected(num.error());
  if (!den)
    return std::unexpected(den.error());
  return num->checked_div(*den)->with_precision(prec_);
}

std::expected<BigFloat, BigIntError> BigFloat::checked_exp() const {
  if (is_zero())
    return BigFloat(1, prec_);
  // Far beyond kLargestExponent; the largest result has `x < 2^31`.
  constexpr std::int64_t kTooLarge = 40;
  if (magnitude() > kTooLarge)
    return is_negative() ? std::expected<BigFloat, BigIntError>(BigFloat(prec_))
                         : std::unexpected(BigIntError::Overflow);
  // The bits before the point do not count for the rest `r`.
  const std::size_t work =
      prec_ + 32 + static_cast<std::size_t>(std::max<std::int64_t>(0, magnitude()));

  // Step 1: Range reduction `x = k * ln(2) + r` so `|r| <= ln(2) / 2`.
  const BigFloat l2 = ln2(work);
  const BigFloat ratio = with_precision(work).checked_div(l2).value();
  const auto k = static_cast<std::int64_t>(std::llround(ratio.to_double()));
  BigFloat r = with_precision(work) - BigFloat(k, work) * l2;

  // Step 2: Halve `r` 6 times so `|r / 64| < 0.006`, making Taylor series converge fast.
  constexpr int kHalvings = 6;
  r = from_mantissa_exp(r.mantissa(), r.exponent() - kHalvings, work);

  BigFloat sum(1, work);
  BigFloat term(1, work);
  const std::int64_t stop_exp = -static_cast<std::int64_t>(work) - 4;
  for (std::int64_t n = 1;; ++n) {
    term = (term * r).checked_div(BigFloat(n, work)).value();
    if (term.is_zero())
      break;
    const std::int64_t msb =
        term.exponent() + static_cast<std::int64_t>(term.mantissa().bit_length());
    sum = sum + term;
    if (msb < stop_exp)
      break;
  }

  // Step 3: Square `kHalvings` times and multiply by `2^k`.
  for (int i = 0; i < kHalvings; ++i)
    sum = sum * sum;

  return from_mantissa_exp(sum.mantissa(), sum.exponent() + k, prec_);
}

bool operator==(const BigFloat& lhs, const BigFloat& rhs) {
  return (lhs <=> rhs) == std::strong_ordering::equal;
}

std::strong_ordering operator<=>(const BigFloat& lhs, const BigFloat& rhs) {
  if (lhs.is_zero() && rhs.is_zero())
    return std::strong_ordering::equal;
  if (lhs.is_negative() != rhs.is_negative())
    return lhs.is_negative() ? std::strong_ordering::less : std::strong_ordering::greater;
  if (lhs.is_zero())
    return rhs.is_negative() ? std::strong_ordering::greater : std::strong_ordering::less;
  if (rhs.is_zero())
    return lhs.is_negative() ? std::strong_ordering::less : std::strong_ordering::greater;

  const std::int64_t l_msb = lhs.exp_ + static_cast<std::int64_t>(lhs.mantissa_.bit_length());
  const std::int64_t r_msb = rhs.exp_ + static_cast<std::int64_t>(rhs.mantissa_.bit_length());
  if (l_msb != r_msb) {
    const auto cmp = l_msb <=> r_msb;
    return lhs.is_negative() ? (0 <=> cmp) : cmp;
  }

  const std::int64_t min_exp = std::min(lhs.exp_, rhs.exp_);
  const BigInt lm = lhs.mantissa_ << static_cast<std::size_t>(lhs.exp_ - min_exp);
  const BigInt rm = rhs.mantissa_ << static_cast<std::size_t>(rhs.exp_ - min_exp);
  return lm <=> rm;
}

} // namespace slang::bigint
