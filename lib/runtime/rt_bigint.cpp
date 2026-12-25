/// @file
/// @brief Runtime `extern "C"` bridge wrapping slang::BigInt for compiled code.

#include "slang/runtime/rt_bigint.h"

#include "rt_format.hpp"

#include "slang/bigint/bigfloat.hpp"
#include "slang/bigint/bigint.hpp"
#include "slang/bigint/bigrat.hpp"
#include "slang/runtime/rt_panic.h"
#include "slang/runtime/rt_string.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <expected>
#include <numbers>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

/// @brief What a `bigint` of a program points to.
struct SlangBigInt {
  slang::BigInt value; ///< The number.
};

/// @brief What a `bigrat` of a program points to.
struct SlangBigRat {
  slang::bigint::BigRat value; ///< The number.
};

/// @brief What a `bigfloat` of a program points to.
struct SlangBigFloat {
  slang::bigint::BigFloat value; ///< The number.
};

namespace {

/// @brief Appends a decimal number.
/// @param out Receives the text.
/// @param text The number, with a minus sign when it is below zero.
/// @param spec How to show it, or null.
void append_decimal(SlangString& out, std::string_view text, const SlangFmtSpec* spec) {
  const bool is_negative = text.starts_with('-');
  if (is_negative)
    text.remove_prefix(1);
  slang::runtime::append_number(out, is_negative, text, 10, spec);
}

/// @brief Returns the bits that a number needs to be exact to some decimal digits.
/// @param digits Decimal digits; the default precision below 1.
std::size_t bits_for(std::int64_t digits) {
  if (digits <= 0)
    return slang::bigint::BigFloat::kDefaultPrecision;
  constexpr double kBitsPerDigit = std::numbers::ln10 / std::numbers::ln2;
  // More would not fit in memory, and the product must fit in the result.
  constexpr std::int64_t kMostDigits = std::int64_t{1} << 40;
  const auto exact = static_cast<double>(std::min(digits, kMostDigits)) * kBitsPerDigit;
  return static_cast<std::size_t>(std::ceil(exact)) + 1;
}

/// @brief Gives a program a number, unless its exponent is out of range.
/// @param value The number.
/// @return A handle that the program owns; 0 for a number that is too close to 0.
SlangBigFloat* handle_of(slang::bigint::BigFloat value) {
  // As in Go's math/big. Without a limit, exponents would wrap around at some point.
  constexpr std::int64_t kLargestMagnitude = std::int64_t{1} << 31;
  if (value.magnitude() > kLargestMagnitude)
    slang_rt_panic("RT0006", "bigfloat out of range: it is above 2 ** (2 ** 31)");
  if (value.magnitude() < -kLargestMagnitude)
    value = slang::bigint::BigFloat(value.precision());
  return new SlangBigFloat{.value = std::move(value)};
}

/// @brief Gives a program the result of a function, or stops it when there is none.
/// @param result The result.
/// @param problem What to say when there is none.
/// @return A handle that the program owns.
SlangBigFloat* handle_of(std::expected<slang::bigint::BigFloat, slang::bigint::BigIntError> result,
                         const char* problem) {
  if (!result) {
    slang_rt_panic("RT0006", problem);
    return new SlangBigFloat{.value = slang::bigint::BigFloat{}};
  }
  return handle_of(std::move(*result));
}

/// @brief Reads a floating-point number, rounding once.
/// @tparam Float `float` or `double`.
/// @param text All of the number, with an optional sign.
/// @param out Receives it.
/// @return 1, or 0 when it is too large, or -1 when @p text is something else.
template <class Float> int32_t parse_float(std::string_view text, Float& out) {
  // from_chars takes no '+', which a number may have in front.
  if (text.size() > 1 && text[0] == '+' && text[1] != '-')
    text.remove_prefix(1);
  const char* const end = text.data() + text.size();
  Float value{};
  // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage): `end` is its end
  const auto res = std::from_chars(text.data(), end, value);
  if (res.ptr != end || (res.ec != std::errc{} && res.ec != std::errc::result_out_of_range))
    return -1;
  if (res.ec == std::errc::result_out_of_range) {
    // from_chars does not tell overflow from underflow; strtod does.
    if constexpr (std::is_same_v<Float, float>)
      value = std::strtof(std::string(text).c_str(), nullptr);
    else
      value = std::strtod(std::string(text).c_str(), nullptr);
    if (std::abs(value) > Float{1})
      return 0;
  }
  out = value;
  return 1;
}

} // namespace

// Documented in rt_bigint.h.
/// @cond
extern "C" {

SlangBigInt* slang_rt_bigint_from_i64(int64_t value) {
  return new SlangBigInt{.value = slang::BigInt(value)};
}

SlangBigInt* slang_rt_bigint_from_str(const char* text) {
  if (text == nullptr)
    return new SlangBigInt{.value = slang::BigInt{}};
  auto parsed = slang::BigInt::parse(text);
  if (!parsed) {
    slang_rt_panic("RT0000", "malformed bigint literal");
    return new SlangBigInt{.value = slang::BigInt{}};
  }
  return new SlangBigInt{.value = std::move(*parsed)};
}

SlangBigInt* slang_rt_bigint_from_decimal(const char* text, int64_t len) {
  return slang_rt_bigint_from_str(std::string(text, static_cast<std::size_t>(len)).c_str());
}

int64_t slang_rt_bigint_to_decimal(const SlangBigInt* value, uint8_t* buf, int64_t cap) {
  const std::string text = value != nullptr ? value->value.to_string() : std::string("0");
  const auto len = static_cast<int64_t>(text.size());
  if (len <= cap)
    std::ranges::copy(text, buf);
  return len;
}

int32_t slang_rt_parse_f64(const char* text, int64_t len, double* out) {
  return parse_float({text, static_cast<std::size_t>(len)}, *out);
}

int32_t slang_rt_parse_f32(const char* text, int64_t len, float* out) {
  return parse_float({text, static_cast<std::size_t>(len)}, *out);
}

int64_t slang_rt_format_f64(double value, uint8_t* buf) {
  std::array<char, slang::runtime::kShortestRoom> digits{};
  const std::string_view text(digits.data(),
                              slang::runtime::write_shortest(std::fabs(value), digits));
  char* const first = reinterpret_cast<char*>(buf);
  char* end = first;
  if (std::signbit(value))
    *end++ = '-';
  end = std::ranges::copy(text, end).out;
  if (text.find_first_of(".e") == std::string_view::npos) {
    *end++ = '.';
    *end++ = '0';
  }
  return end - first;
}

SlangBigInt* slang_rt_bigint_clone(const SlangBigInt* src) {
  if (src == nullptr)
    return new SlangBigInt{.value = slang::BigInt{}};
  return new SlangBigInt{.value = src->value};
}

void slang_rt_bigint_drop(SlangBigInt* val) {
  delete val;
}

SlangBigInt* slang_rt_bigint_add(const SlangBigInt* a, const SlangBigInt* b) {
  return new SlangBigInt{.value = a->value + b->value};
}

SlangBigInt* slang_rt_bigint_sub(const SlangBigInt* a, const SlangBigInt* b) {
  return new SlangBigInt{.value = a->value - b->value};
}

SlangBigInt* slang_rt_bigint_mul(const SlangBigInt* a, const SlangBigInt* b) {
  return new SlangBigInt{.value = a->value * b->value};
}

SlangBigInt* slang_rt_bigint_div(const SlangBigInt* a, const SlangBigInt* b) {
  auto res = a->value.checked_div(b->value);
  if (!res) {
    slang_rt_panic("RT0001", "bigint division by zero");
    return new SlangBigInt{.value = slang::BigInt{}};
  }
  return new SlangBigInt{.value = std::move(*res)};
}

SlangBigInt* slang_rt_bigint_and(const SlangBigInt* a, const SlangBigInt* b) {
  return new SlangBigInt{.value = a->value & b->value};
}

SlangBigInt* slang_rt_bigint_or(const SlangBigInt* a, const SlangBigInt* b) {
  return new SlangBigInt{.value = a->value | b->value};
}

SlangBigInt* slang_rt_bigint_xor(const SlangBigInt* a, const SlangBigInt* b) {
  return new SlangBigInt{.value = a->value ^ b->value};
}

SlangBigInt* slang_rt_bigint_shl(const SlangBigInt* a, const SlangBigInt* amount) {
  // 2^30 bits is 128 MiB; more is a mistake rather than a number.
  const slang::BigInt limit(std::int64_t{1} << 30);
  if (amount->value.is_negative() || amount->value > limit)
    slang_rt_panic("RT0005", "bigint shift amount out of range");
  const auto bits = static_cast<std::size_t>(slang_rt_bigint_to_i64(amount));
  return new SlangBigInt{.value = a->value << bits};
}

SlangBigInt* slang_rt_bigint_shr(const SlangBigInt* a, const SlangBigInt* amount) {
  if (amount->value.is_negative())
    slang_rt_panic("RT0005", "bigint shift amount out of range");
  // Past every bit only the sign is left.
  const slang::BigInt limit(std::int64_t{1} << 30);
  const auto bits = static_cast<std::size_t>(
      amount->value > limit ? std::int64_t{1} << 30 : slang_rt_bigint_to_i64(amount));
  return new SlangBigInt{.value = a->value >> bits};
}

SlangBigInt* slang_rt_bigint_not(const SlangBigInt* a) {
  return new SlangBigInt{.value = ~a->value};
}

SlangBigInt* slang_rt_bigint_mod(const SlangBigInt* a, const SlangBigInt* b) {
  auto res = a->value.checked_mod(b->value);
  if (!res) {
    slang_rt_panic("RT0001", "bigint modulo by zero");
    return new SlangBigInt{.value = slang::BigInt{}};
  }
  return new SlangBigInt{.value = std::move(*res)};
}

SlangBigInt* slang_rt_bigint_pow(const SlangBigInt* base, const SlangBigInt* exp) {
  // 2^30 bits is 128 MiB; more is a mistake rather than a number.
  auto res = base->value.checked_pow(exp->value, std::int64_t{1} << 30);
  if (!res) {
    slang_rt_panic("RT0005", exp->value.is_negative() ? "negative exponent of a bigint"
                                                      : "bigint exponent out of range");
    return new SlangBigInt{.value = slang::BigInt{}};
  }
  return new SlangBigInt{.value = std::move(*res)};
}

SlangBigInt* slang_rt_bigint_neg(const SlangBigInt* a) {
  return new SlangBigInt{.value = -(a->value)};
}

int32_t slang_rt_bigint_cmp(const SlangBigInt* a, const SlangBigInt* b) {
  const auto ord = a->value <=> b->value;
  if (ord < 0)
    return -1;
  if (ord > 0)
    return 1;
  return 0;
}

int64_t slang_rt_bigint_to_i64(const SlangBigInt* a) {
  if (a == nullptr)
    return 0;
  if (auto v = a->value.to_i64())
    return *v;
  const auto words = a->value.to_twos_complement_words(64);
  return words.empty() ? 0 : static_cast<int64_t>(words[0]);
}

SlangBigInt* slang_rt_bigint_from_words(const uint64_t* words, int64_t count, int32_t is_signed) {
  return new SlangBigInt{.value = slang::BigInt::from_twos_complement_words(
                             {words, static_cast<std::size_t>(count)}, is_signed != 0)};
}

void slang_rt_bigint_to_words(const SlangBigInt* a, uint64_t* words, int64_t count) {
  const auto size = static_cast<std::size_t>(count);
  const auto limbs = a->value.to_twos_complement_words(size * 64);
  for (std::size_t i = 0; i < size; ++i)
    words[i] = i < limbs.size() ? limbs[i] : 0;
}

SlangBigInt* slang_rt_bigint_from_f64(double value) {
  if (!std::isfinite(value)) {
    slang_rt_panic("RT0006", "cannot convert NaN or infinity to bigint");
    return new SlangBigInt{.value = slang::BigInt{}};
  }
  int exp = 0;
  const double fraction = std::frexp(std::trunc(value), &exp);
  // A double has 53 significant bits, so this is exact.
  const auto mantissa = static_cast<int64_t>(std::ldexp(fraction, 53));
  exp -= 53;
  slang::BigInt result(mantissa);
  if (exp > 0)
    result = result * *slang::BigInt(int64_t{2}).checked_pow(exp);
  else if (exp < 0)
    result = slang::BigInt(mantissa / (int64_t{1} << std::min(-exp, 62)));
  return new SlangBigInt{.value = std::move(result)};
}

double slang_rt_bigint_to_f64(const SlangBigInt* a) {
  return a->value.to_double();
}

float slang_rt_bigint_to_f32(const SlangBigInt* a) {
  return a->value.to_float();
}

SlangBigRat* slang_rt_bigrat_from_i64(int64_t num, int64_t den) {
  auto res = slang::bigint::BigRat::make(slang::BigInt(num), slang::BigInt(den));
  if (!res) {
    slang_rt_panic("RT0001", "bigrat division by zero");
    return new SlangBigRat{.value = slang::bigint::BigRat{}};
  }
  return new SlangBigRat{.value = std::move(*res)};
}

SlangBigRat* slang_rt_bigrat_from_bigint(const SlangBigInt* value) {
  return new SlangBigRat{.value = slang::bigint::BigRat(value->value)};
}

SlangBigInt* slang_rt_bigrat_num(const SlangBigRat* a) {
  return new SlangBigInt{.value = a->value.numerator()};
}

SlangBigInt* slang_rt_bigrat_den(const SlangBigRat* a) {
  return new SlangBigInt{.value = a->value.denominator()};
}

uint64_t slang_rt_bigint_bit_len(const SlangBigInt* a) {
  return a->value.bit_length();
}

double slang_rt_bigrat_to_f64(const SlangBigRat* a) {
  return a->value.to_double();
}

float slang_rt_bigrat_to_f32(const SlangBigRat* a) {
  return a->value.to_float();
}

double slang_rt_bigfloat_to_f64(const SlangBigFloat* a) {
  return a->value.to_double();
}

float slang_rt_bigfloat_to_f32(const SlangBigFloat* a) {
  return a->value.to_float();
}

SlangBigRat* slang_rt_bigrat_clone(const SlangBigRat* src) {
  return src != nullptr ? new SlangBigRat(*src) : slang_rt_bigrat_from_i64(0, 1);
}

void slang_rt_bigrat_drop(SlangBigRat* val) {
  delete val;
}

SlangBigRat* slang_rt_bigrat_add(const SlangBigRat* a, const SlangBigRat* b) {
  return new SlangBigRat{.value = a->value + b->value};
}

SlangBigRat* slang_rt_bigrat_sub(const SlangBigRat* a, const SlangBigRat* b) {
  return new SlangBigRat{.value = a->value - b->value};
}

SlangBigRat* slang_rt_bigrat_mul(const SlangBigRat* a, const SlangBigRat* b) {
  return new SlangBigRat{.value = a->value * b->value};
}

SlangBigRat* slang_rt_bigrat_div(const SlangBigRat* a, const SlangBigRat* b) {
  auto res = a->value.checked_div(b->value);
  if (!res) {
    slang_rt_panic("RT0001", "bigrat division by zero");
    return new SlangBigRat{.value = slang::bigint::BigRat{}};
  }
  return new SlangBigRat{.value = std::move(*res)};
}

SlangBigRat* slang_rt_bigrat_mod(const SlangBigRat* a, const SlangBigRat* b) {
  auto res = a->value.checked_mod(b->value);
  if (!res) {
    slang_rt_panic("RT0001", "bigrat remainder by zero");
    return new SlangBigRat{.value = slang::bigint::BigRat{}};
  }
  return new SlangBigRat{.value = std::move(*res)};
}

SlangBigRat* slang_rt_bigrat_neg(const SlangBigRat* a) {
  return new SlangBigRat{.value = -(a->value)};
}

int32_t slang_rt_bigrat_cmp(const SlangBigRat* a, const SlangBigRat* b) {
  const auto ord = a->value <=> b->value;
  if (ord < 0)
    return -1;
  if (ord > 0)
    return 1;
  return 0;
}

void slang_rt_fmt_bigint(SlangString* out, const SlangBigInt* value, const SlangFmtSpec* spec) {
  const int radix = slang::runtime::radix_of(spec);
  std::string digits = value->value.abs().to_string(radix).value_or("0");
  if (spec != nullptr && spec->kind == 'x')
    std::ranges::transform(digits, digits.begin(),
                           [](char c) { return c >= 'A' ? static_cast<char>(c - 'A' + 'a') : c; });
  slang::runtime::append_number(*out, value->value.is_negative(), digits, radix, spec);
}

void slang_rt_fmt_bigrat(SlangString* out, const SlangBigRat* value, const SlangFmtSpec* spec) {
  append_decimal(*out, value->value.to_string(), spec);
}

SlangBigFloat* slang_rt_bigfloat_from_i64(int64_t value, int64_t digits) {
  return new SlangBigFloat{.value = slang::bigint::BigFloat(value, bits_for(digits))};
}

SlangBigFloat* slang_rt_bigfloat_from_f64(double value, int64_t digits) {
  if (!std::isfinite(value))
    slang_rt_panic("RT0006", "cannot convert NaN or infinity to bigfloat");
  return new SlangBigFloat{.value = slang::bigint::BigFloat::from_double(value, bits_for(digits))};
}

SlangBigFloat* slang_rt_bigfloat_from_bigint(const SlangBigInt* value, int64_t digits) {
  return handle_of(slang::bigint::BigFloat(value->value, bits_for(digits)));
}

SlangBigFloat* slang_rt_bigfloat_clone(const SlangBigFloat* src) {
  return src != nullptr ? new SlangBigFloat(*src) : slang_rt_bigfloat_from_i64(0, 0);
}

void slang_rt_bigfloat_drop(SlangBigFloat* val) {
  delete val;
}

SlangBigFloat* slang_rt_bigfloat_add(const SlangBigFloat* a, const SlangBigFloat* b) {
  return handle_of(a->value + b->value);
}

SlangBigFloat* slang_rt_bigfloat_sub(const SlangBigFloat* a, const SlangBigFloat* b) {
  return handle_of(a->value - b->value);
}

SlangBigFloat* slang_rt_bigfloat_mul(const SlangBigFloat* a, const SlangBigFloat* b) {
  return handle_of(a->value * b->value);
}

SlangBigFloat* slang_rt_bigfloat_div(const SlangBigFloat* a, const SlangBigFloat* b) {
  auto res = a->value.checked_div(b->value);
  if (!res) {
    slang_rt_panic("RT0001", "bigfloat division by zero");
    return new SlangBigFloat{.value = slang::bigint::BigFloat{}};
  }
  return handle_of(std::move(*res));
}

SlangBigFloat* slang_rt_bigfloat_mod(const SlangBigFloat* a, const SlangBigFloat* b) {
  auto res = a->value.checked_mod(b->value);
  if (!res) {
    slang_rt_panic("RT0001", "bigfloat remainder by zero");
    return new SlangBigFloat{.value = slang::bigint::BigFloat{}};
  }
  return handle_of(std::move(*res));
}

SlangBigFloat* slang_rt_bigfloat_neg(const SlangBigFloat* a) {
  return new SlangBigFloat{.value = -(a->value)};
}

SlangBigFloat* slang_rt_bigfloat_sqrt(const SlangBigFloat* a) {
  return handle_of(a->value.checked_sqrt(), "square root of a negative bigfloat");
}

SlangBigFloat* slang_rt_bigfloat_exp(const SlangBigFloat* a) {
  return handle_of(a->value.checked_exp(), "bigfloat out of range: it is above 2 ** (2 ** 31)");
}

SlangBigFloat* slang_rt_bigfloat_ln(const SlangBigFloat* a) {
  return handle_of(a->value.checked_ln(), "logarithm of a bigfloat that is not above 0");
}

SlangBigFloat* slang_rt_bigfloat_log2(const SlangBigFloat* a) {
  return handle_of(a->value.checked_log2(), "logarithm of a bigfloat that is not above 0");
}

SlangBigFloat* slang_rt_bigfloat_log10(const SlangBigFloat* a) {
  return handle_of(a->value.checked_log10(), "logarithm of a bigfloat that is not above 0");
}

SlangBigFloat* slang_rt_bigfloat_log(const SlangBigFloat* a, const SlangBigFloat* base) {
  return handle_of(a->value.checked_log(base->value),
                   "logarithm of a bigfloat that is not above 0, or to a base that is 1 or not "
                   "above 0");
}

int32_t slang_rt_bigfloat_cmp(const SlangBigFloat* a, const SlangBigFloat* b) {
  const auto ord = a->value <=> b->value;
  if (ord < 0)
    return -1;
  if (ord > 0)
    return 1;
  return 0;
}

void slang_rt_fmt_bigfloat(SlangString* out, const SlangBigFloat* value, const SlangFmtSpec* spec) {
  const bool is_fixed = spec != nullptr && (spec->precision >= 0 || spec->kind == 'f');
  append_decimal(*out,
                 is_fixed ? value->value.to_fixed(
                                spec->precision < 0 ? 6 : static_cast<std::size_t>(spec->precision))
                          : value->value.to_string(),
                 spec);
}

} // extern "C"
/// @endcond
