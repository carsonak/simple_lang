/// @file
/// @brief Constants and the literals they are made of.

#include "constant_types.hpp"
#include "lengths.hpp"
#include "constants.hpp"
#include "module_analyzer.hpp"

#include "slang/support/format.hpp"
#include "slang/support/target_features.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include "slang/diag/codes.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/ast/operators.hpp"
#include "slang/ast/types.hpp"
#include "slang/hir/items.hpp"

namespace slang::sema {

using namespace slang::hir;

namespace {

/// Largest power worked out while compiling: far past the widest type, and
/// small enough that a mistake does not stall the compiler.
constexpr std::int64_t kMaxConstBits = std::int64_t{1} << 20;

/// @brief Tests whether @p value fits inside a signed `bits`-bit two's-complement integer.
/// @param value Exact BigInt literal value.
/// @param bits Bit width (`1..65535`).
/// @return `true` if `-2^(bits-1) <= value <= 2^(bits-1) - 1`.
bool fits_signed_bits(const BigInt& value, std::uint32_t bits)
{
    if (bits == 64) {
        static const BigInt kMin(std::numeric_limits<std::int64_t>::min());
        static const BigInt kMax(std::numeric_limits<std::int64_t>::max());
        return value >= kMin && value <= kMax;
    }
    const auto half =
        BigInt(2).checked_pow(static_cast<std::int64_t>(bits - 1));
    if (!half)
        return false;
    const BigInt min_val = -(*half);
    const BigInt max_val = (*half) - BigInt(1);
    return value >= min_val && value <= max_val;
}

/// @brief Tests whether @p value fits inside an unsigned `bits`-bit integer.
/// @param value Exact BigInt literal value.
/// @param bits Bit width (`1..65535`).
/// @return `true` if `0 <= value <= 2^bits - 1`.
bool fits_unsigned_bits(const BigInt& value, std::uint32_t bits)
{
    if (value.is_negative())
        return false;
    if (bits == 64) {
        static const BigInt kMax =
            BigInt::from_u64(std::numeric_limits<std::uint64_t>::max());
        return value <= kMax;
    }
    const auto limit = BigInt(2).checked_pow(static_cast<std::int64_t>(bits));
    if (!limit)
        return false;
    return value < *limit;
}

/// @brief Tests whether a value is one of a type; only integers can be too large.
bool fits_type(const TypeTable& types, const ConstValue& value, TypeId type)
{
    const auto* number = std::get_if<BigInt>(&value);
    const auto& kind = types.get(type).kind;
    if (number == nullptr)
        return true;
    if (const auto* s = std::get_if<SignedIntType>(&kind))
        return fits_signed_bits(*number, s->bits);
    const auto* u = std::get_if<UnsignedIntType>(&kind);
    return u == nullptr || fits_unsigned_bits(*number, u->bits);
}

/// @brief Computes with floats as the program would.
/// @param op Operator between the two.
/// @param lhs A float, or a whole number that is written beside one.
/// @param rhs As @p lhs.
/// @param is_f32 Whether the result has the precision of an `f32`.
/// @return The value; nothing for operators that floats do not have here.
std::optional<ConstValue> fold_floats(ast::BinaryOp op, const ConstValue& lhs,
                                      const ConstValue& rhs, bool is_f32)
{
    const auto real = [](const ConstValue& value) -> std::optional<double> {
        if (const auto* number = std::get_if<BigInt>(&value))
            return number->to_double();
        const auto* given = std::get_if<double>(&value);
        return given == nullptr ? std::nullopt : std::optional(*given);
    };
    const auto a = real(lhs);
    const auto b = real(rhs);
    if (!a || !b)
        return std::nullopt;
    const auto rounded = [is_f32](double value) {
        return ConstValue{is_f32 ? static_cast<double>(static_cast<float>(value))
                                 : value};
    };
    switch (op) {
    case ast::BinaryOp::Add: return rounded(*a + *b);
    case ast::BinaryOp::Sub: return rounded(*a - *b);
    case ast::BinaryOp::Mul: return rounded(*a * *b);
    case ast::BinaryOp::Div:
        // What that gives is seldom meant; a program can still compute it.
        return *b == 0 ? std::nullopt : std::optional(rounded(*a / *b));
    case ast::BinaryOp::Lt: return ConstValue{*a < *b};
    case ast::BinaryOp::Le: return ConstValue{*a <= *b};
    case ast::BinaryOp::Gt: return ConstValue{*a > *b};
    case ast::BinaryOp::Ge: return ConstValue{*a >= *b};
    default: return std::nullopt;
    }
}

/// @brief Tests whether @p text is well-formed UTF-8, without overlong forms,
///        surrogates, or code points past U+10FFFF.
bool is_utf8(std::string_view text)
{
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        std::size_t length = 1;
        std::uint32_t low = 0;
        std::uint32_t code = lead;
        if (lead >= 0x80) {
            if (lead >= 0xC2 && lead <= 0xDF) {
                length = 2;
                low = 0x80;
                code = lead & 0x1FU;
            } else if (lead >= 0xE0 && lead <= 0xEF) {
                length = 3;
                low = 0x800;
                code = lead & 0x0FU;
            } else if (lead >= 0xF0 && lead <= 0xF4) {
                length = 4;
                low = 0x10000;
                code = lead & 0x07U;
            } else {
                return false;
            }
        }
        if (text.size() - i < length)
            return false;
        for (std::size_t k = 1; k < length; ++k) {
            const auto next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0U) != 0x80U)
                return false;
            code = (code << 6U) | (next & 0x3FU);
        }
        if (code < low || code > 0x10FFFF ||
            (code >= 0xD800 && code <= 0xDFFF))
            return false;
        i += length;
    }
    return true;
}

} // namespace

void Constants::resolve_top_const(const std::string& name,
                                       const ast::ConstDecl* decl)
{
    if (a_.resolved_consts_.contains(name))
        return;
    if (!a_.resolving_consts_.insert(name).second) {
        a_.diag_.report(
            Code::S0002, support::format("cyclic const initializer for '{}'", name),
            decl->span);
        a_.resolved_consts_[name] = {a_.mod_.types.error_ty(), std::monostate{}};
        return;
    }
    // Names in the initializer are looked up in the constant's module.
    const auto dot = name.rfind('.');
    const std::string outer = std::exchange(
        a_.cur_module_prefix_,
        dot == std::string::npos ? std::string{} : name.substr(0, dot));
    const bool outer_failed = std::exchange(a_.const_failed_, false);
    define_const(name, decl);
    a_.const_failed_ = outer_failed;
    // The error has been reported; using the constant is not another one.
    a_.resolved_consts_.try_emplace(name, a_.mod_.types.error_ty(), std::monostate{});
    a_.cur_module_prefix_ = outer;
    a_.resolving_consts_.erase(name);
}

void Constants::report_not_constant(std::string_view name,
                                         source::SourceSpan span)
{
    if (a_.const_failed_)
        return;
    a_.diag_.report(Code::S0003,
                 support::format("module const '{}' requires a compile-time "
                                 "constant initializer",
                                 name),
                 span);
}

TypeId Constants::const_value_type(const ConstValue& value) const
{
    if (const auto* number = std::get_if<BigInt>(&value))
        return default_int_type_for_literal(*number);
    if (std::holds_alternative<double>(value))
        return a_.mod_.types.f64_ty();
    if (std::holds_alternative<bool>(value))
        return a_.mod_.types.bool_ty();
    if (std::holds_alternative<std::uint32_t>(value))
        return a_.mod_.types.char_ty();
    if (std::holds_alternative<std::string>(value))
        return a_.mod_.types.str_ty();
    return a_.mod_.types.error_ty();
}

void Constants::require_const_type(const ConstValue& value, TypeId type,
                                        std::string_view what,
                                        source::SourceSpan span)
{
    if (const auto* text = std::get_if<std::string>(&value))
        require_text(*text, span);
    if (type == a_.mod_.types.error_ty())
        return;
    const TypeTable& types = a_.mod_.types;
    const bool fits = std::visit(
        [&](const auto& v) {
            using V = std::decay_t<decltype(v)>;
            if constexpr (std::is_same_v<V, BigInt>)
                return types.is_numeric(type);
            else if constexpr (std::is_same_v<V, double>)
                return types.is_float(type);
            else if constexpr (std::is_same_v<V, bool>)
                return type == types.bool_ty();
            else if constexpr (std::is_same_v<V, std::uint32_t>)
                return type == types.char_ty();
            else if constexpr (std::is_same_v<V, std::string>)
                return type == types.str_ty();
            else
                return true;
        },
        value);
    if (!fits) {
        a_.diag_.report(Code::S0010,
                     support::format("{} is not a '{}'", what,
                                 a_.mod_.types.to_string(type)),
                     span);
    } else if (const auto* number = std::get_if<BigInt>(&value)) {
        validate_int_fits_type(*number, type, span);
    }
}

void Constants::define_const(const std::string& name,
                                  const ast::ConstDecl* decl)
{
    const TypeId expected = decl->type != nullptr
                                ? a_.resolve_type(decl->type, {}, {})
                                : kInvalidTypeId;
    if (const auto* list =
            std::get_if<ast::ArrayLitExpr>(&decl->init->kind)) {
        define_const_array(name, decl, *list, expected);
        return;
    }

    const TypeId own = ConstantTypes(a_).of(decl->init);
    if (own == a_.mod_.types.error_ty())
        return;
    auto val = eval_const_expr(decl->init,
                               expected != kInvalidTypeId ? expected : own);
    if (!val.has_value()) {
        report_not_constant(name, decl->span);
        return;
    }

    if (expected != kInvalidTypeId && own != kInvalidTypeId && own != expected) {
        if (expected != a_.mod_.types.error_ty())
            a_.diag_.report(Code::S0010,
                         support::format("'{}' must be '{}', not '{}'", name,
                                         a_.mod_.types.to_string(expected),
                                         a_.mod_.types.to_string(own)),
                         decl->init->span, "convert it with 'as'");
        return;
    }
    const TypeId type = expected != kInvalidTypeId ? expected
                        : own != kInvalidTypeId    ? own
                                                   : const_value_type(*val);
    require_const_type(*val, type,
                       support::format("the value of '{}'", name),
                       decl->init->span);
    a_.resolved_consts_[name] = std::pair<TypeId, ConstValue>{type, *val};
    a_.mod_.consts.push_back(HirConst{
        .name = name,
        .is_pub = decl->is_pub,
        .type = type,
        .value = std::move(*val),
    });
}

void Constants::define_const_array(const std::string& name,
                                        const ast::ConstDecl* decl,
                                        const ast::ArrayLitExpr& list,
                                        TypeId expected)
{
    if (expected == a_.mod_.types.error_ty())
        return;
    TypeId elem = kInvalidTypeId;
    std::optional<std::uint64_t> wanted;
    if (expected != kInvalidTypeId) {
        const auto* array =
            std::get_if<ArrayType>(&a_.mod_.types.get(expected).kind);
        if (array == nullptr) {
            a_.diag_.report(
                Code::S0010,
                support::format("'{}' is given an array, not a '{}'", name,
                            a_.mod_.types.to_string(expected)),
                decl->init->span, "write its type as '[N]T'");
            return;
        }
        elem = array->elem;
        wanted = array->length;
    }

    std::vector<ConstValue> values;
    for (const ast::Expr* item : list.elements) {
        // `0 as u8` states the element type.
        const TypeId own = ConstantTypes(a_).of(item);
        if (elem == kInvalidTypeId)
            elem = own;
        if (own != kInvalidTypeId && own != elem) {
            if (own != a_.mod_.types.error_ty() && elem != a_.mod_.types.error_ty())
                a_.diag_.report(
                    Code::S0010,
                    support::format("an element of '{}' must be '{}', not '{}'",
                                    name, a_.mod_.types.to_string(elem),
                                    a_.mod_.types.to_string(own)),
                    item->span, "convert it with 'as'");
            return;
        }
        auto folded = eval_const_expr(item, elem);
        if (!folded.has_value()) {
            report_not_constant(name, item->span);
            return;
        }
        if (elem == kInvalidTypeId)
            elem = const_value_type(*folded);
        require_const_type(*folded, elem,
                           support::format("an element of '{}'", name),
                           item->span);
        values.push_back(std::move(*folded));
    }
    if (elem == kInvalidTypeId) {
        a_.diag_.report(Code::S0010,
                     support::format("'{}' needs a type", name),
                     decl->span, "write its type as '[0]T'");
        return;
    }
    const auto& kind = a_.mod_.types.get(elem).kind;
    if (!std::holds_alternative<SignedIntType>(kind) &&
        !std::holds_alternative<UnsignedIntType>(kind) &&
        !std::holds_alternative<FloatType>(kind) &&
        elem != a_.mod_.types.bool_ty() && elem != a_.mod_.types.char_ty() &&
        elem != a_.mod_.types.str_ty()) {
        if (elem != a_.mod_.types.error_ty())
            a_.diag_.report(
                Code::S0003,
                support::format("a constant array cannot hold '{}'",
                            a_.mod_.types.to_string(elem)),
                decl->init->span,
                "use numbers, 'bool', 'char', or 'str'");
        return;
    }

    std::uint64_t length = values.size();
    if (list.repeat != nullptr) {
        const auto repeat = array_length(list.repeat);
        if (!repeat)
            return;
        length = *repeat;
    }
    if (wanted.has_value() && *wanted != length) {
        a_.diag_.report(
            Code::S0010,
            support::format("'{}' has {} element(s), not {}", name, length,
                        *wanted),
            decl->init->span);
        return;
    }
    const TypeId type = a_.mod_.types.intern_array(elem, length);
    a_.resolved_consts_[name] =
        std::pair<TypeId, ConstValue>{type, std::monostate{}};
    a_.mod_.consts.push_back(HirConst{
        .name = name,
        .is_pub = decl->is_pub,
        .type = type,
        .value = std::monostate{},
        .elements = std::move(values),
    });
}

std::optional<std::uint64_t> Constants::array_length(const ast::Expr* expr)
{
    const bool outer_failed = std::exchange(a_.const_failed_, false);
    const auto value = eval_const_expr(expr, a_.mod_.types.usize_ty());
    const bool reported = std::exchange(a_.const_failed_, outer_failed);
    if (reported) {
        a_.const_failed_ = true;
        return std::nullopt;
    }
    const auto* number = value ? std::get_if<BigInt>(&*value) : nullptr;
    if (number == nullptr) {
        a_.report_once(Code::S0007,
                    "array length must be a compile-time constant integer",
                    expr->span,
                    "write a number, a constant, or a length parameter on its "
                    "own");
        return std::nullopt;
    }
    if (number->is_negative() || !fits_unsigned_bits(*number, 32)) {
        a_.report_once(Code::S0007, "array length must be a non-negative u32",
                    expr->span);
        return std::nullopt;
    }
    return std::stoull(number->to_string());
}

std::optional<ConstValue>
Constants::const_value_of(const std::string& name)
{
    const auto decl = a_.const_decls_.find(name);
    if (decl == a_.const_decls_.end())
        return std::nullopt;
    resolve_top_const(name, decl->second);
    const auto& [type, value] = a_.resolved_consts_.at(name);
    if (type == a_.mod_.types.error_ty())
        a_.const_failed_ = true;
    // An array has no single value to fold.
    else if (!std::holds_alternative<std::monostate>(value))
        return value;
    return std::nullopt;
}

std::optional<ConstValue> Constants::eval_const_expr(const ast::Expr* expr,
                                                          TypeId expected)
{
    if (expr == nullptr)
        return std::nullopt;
    return std::visit(
        [this, expected](const auto& e) -> std::optional<ConstValue> {
            using T = std::decay_t<decltype(e)>;
            if constexpr (std::is_same_v<T, ast::IntLitExpr>) {
                return ConstValue{e.value};
            } else if constexpr (std::is_same_v<T, ast::FloatLitExpr>) {
                return ConstValue{expected == a_.mod_.types.f32_ty()
                                      ? static_cast<double>(static_cast<float>(e.value))
                                      : e.value};
            } else if constexpr (std::is_same_v<T, ast::BoolLitExpr>) {
                return ConstValue{e.value};
            } else if constexpr (std::is_same_v<T, ast::CharLitExpr>) {
                return ConstValue{e.codepoint};
            } else if constexpr (std::is_same_v<T, ast::StringLitExpr>) {
                if (e.is_bytes)
                    return std::nullopt;
                return ConstValue{std::string(e.value)};
            } else if constexpr (std::is_same_v<T, ast::IdentExpr>) {
                const std::string name(e.name);
                if (const auto* loc = a_.lookup_local(name)) {
                    // Also without a value: it hides a constant of that name.
                    return loc->is_const ? loc->const_val : std::nullopt;
                }
                if (auto length = Lengths(a_).number(name))
                    return ConstValue{std::move(*length)};
                return const_value_of(a_.resolve_local_or_qualified(name));
            } else if constexpr (std::is_same_v<T, ast::FieldExpr>) {
                // `module.NAME`; a local of that name hides the module.
                const auto* base = std::get_if<ast::IdentExpr>(&e.target->kind);
                if (base == nullptr ||
                    a_.lookup_local(std::string(base->name)) != nullptr)
                    return std::nullopt;
                const std::string* imported =
                    a_.find_import(base->name, e.target->span);
                return imported == nullptr
                           ? std::nullopt
                           : const_value_of(a_.imported_item(*imported, e.field,
                                                          e.target->span));
            } else if constexpr (std::is_same_v<T, ast::CastExpr>) {
                if (e.is_fits)
                    return std::nullopt;
                ConstantTypes types(a_);
                const TypeId from = types.of(e.operand);
                const auto inner = eval_const_expr(e.operand, from);
                if (!inner || (from != kInvalidTypeId && !fits_type(a_.mod_.types, *inner, from)))
                    return std::nullopt;
                return types.cast(*inner, types.target(e.target_type));
            } else if constexpr (std::is_same_v<T, ast::UnaryExpr>) {
                auto inner = eval_const_expr(e.operand, expected);
                if (!inner) return std::nullopt;
                if (e.op == ast::UnaryOp::Neg) {
                    if (auto* bi = std::get_if<BigInt>(&*inner))
                        return ConstValue{-(*bi)};
                    if (auto* d = std::get_if<double>(&*inner))
                        return ConstValue{-(*d)};
                } else if (e.op == ast::UnaryOp::Pos) {
                    return inner;
                } else if (e.op == ast::UnaryOp::Not) {
                    if (auto* b = std::get_if<bool>(&*inner))
                        return ConstValue{!(*b)};
                } else if (e.op == ast::UnaryOp::BitNot &&
                           expected != kInvalidTypeId) {
                    const auto* bits = std::get_if<BigInt>(&*inner);
                    if (bits == nullptr)
                        return std::nullopt;
                    const auto* u = std::get_if<UnsignedIntType>(
                        &a_.mod_.types.get(expected).kind);
                    // Flips the bits that the type has.
                    return u == nullptr
                               ? ConstValue{~*bits}
                               : ConstValue{(BigInt(1) << u->bits) -
                                            BigInt(1) - *bits};
                }
                return std::nullopt;
            } else if constexpr (std::is_same_v<T, ast::BinaryExpr>) {
                const bool compares =
                    e.op == ast::BinaryOp::Eq || e.op == ast::BinaryOp::Ne ||
                    e.op == ast::BinaryOp::Lt || e.op == ast::BinaryOp::Le ||
                    e.op == ast::BinaryOp::Gt || e.op == ast::BinaryOp::Ge;
                const TypeId operand = compares ? kInvalidTypeId : expected;
                auto lv = eval_const_expr(e.lhs, operand);
                auto rv = eval_const_expr(e.rhs, operand);
                if (!lv || !rv) return std::nullopt;
                if (std::holds_alternative<double>(*lv) ||
                    std::holds_alternative<double>(*rv))
                    return fold_floats(e.op, *lv, *rv,
                                       expected == a_.mod_.types.f32_ty());
                if (auto* l = std::get_if<BigInt>(&*lv)) {
                    if (auto* r = std::get_if<BigInt>(&*rv)) {
                        switch (e.op) {
                        case ast::BinaryOp::Add: return ConstValue{*l + *r};
                        case ast::BinaryOp::Sub: return ConstValue{*l - *r};
                        case ast::BinaryOp::Mul: return ConstValue{*l * *r};
                        case ast::BinaryOp::Div: {
                            auto d = l->checked_div(*r);
                            return d ? std::optional<ConstValue>{*d}
                                     : std::nullopt;
                        }
                        case ast::BinaryOp::Mod: {
                            auto m = l->checked_mod(*r);
                            return m ? std::optional<ConstValue>{*m}
                                     : std::nullopt;
                        }
                        case ast::BinaryOp::Pow: {
                            auto p = l->checked_pow(*r, kMaxConstBits);
                            return p ? std::optional<ConstValue>{*p}
                                     : std::nullopt;
                        }
                        case ast::BinaryOp::Eq: return ConstValue{*l == *r};
                        case ast::BinaryOp::Ne: return ConstValue{*l != *r};
                        case ast::BinaryOp::Lt: return ConstValue{*l < *r};
                        case ast::BinaryOp::Le: return ConstValue{*l <= *r};
                        case ast::BinaryOp::Gt: return ConstValue{*l > *r};
                        case ast::BinaryOp::Ge: return ConstValue{*l >= *r};
                        case ast::BinaryOp::BitAnd: return ConstValue{*l & *r};
                        case ast::BinaryOp::BitOr: return ConstValue{*l | *r};
                        case ast::BinaryOp::BitXor: return ConstValue{*l ^ *r};
                        case ast::BinaryOp::Shl:
                        case ast::BinaryOp::Shr: {
                            if (r->is_negative() || *r > BigInt(kMaxConstBits))
                                return std::nullopt;
                            const std::size_t count =
                                std::stoull(r->to_string());
                            return ConstValue{e.op == ast::BinaryOp::Shl
                                                  ? *l << count
                                                  : *l >> count};
                        }
                        default: return std::nullopt;
                        }
                    }
                }
                if (auto* l = std::get_if<bool>(&*lv)) {
                    if (auto* r = std::get_if<bool>(&*rv)) {
                        if (e.op == ast::BinaryOp::And) return ConstValue{*l && *r};
                        if (e.op == ast::BinaryOp::Or) return ConstValue{*l || *r};
                        if (e.op == ast::BinaryOp::Eq) return ConstValue{*l == *r};
                        if (e.op == ast::BinaryOp::Ne) return ConstValue{*l != *r};
                    }
                }
                return std::nullopt;
            } else if constexpr (std::is_same_v<T, ast::CallExpr>) {
                const auto* id = std::get_if<ast::IdentExpr>(&e.callee->kind);
                if (id != nullptr && id->name == "target_has" &&
                    id->generic_args.empty() && e.args.size() == 1) {
                    const auto arg =
                        eval_const_expr(e.args[0], a_.mod_.types.str_ty());
                    const auto* feat =
                        arg ? std::get_if<std::string>(&*arg) : nullptr;
                    if (feat != nullptr &&
                        support::is_known_target_feature(*feat))
                        return ConstValue{
                            a_.cur_target_features_.contains(*feat)};
                }
                return std::nullopt;
            } else {
                return std::nullopt;
            }
        },
        expr->kind);
}

TypeId Constants::default_int_type_for_literal(const BigInt& val) const
{
    if (fits_signed_bits(val, 64))
        return a_.mod_.types.i64_ty();
    // Auto-promote unannotated integer literals exceeding i64 to bigint.
    return a_.mod_.types.bigint_ty();
}

void Constants::validate_int_fits_type(const BigInt& val, TypeId target,
                                            source::SourceSpan span)
{
    const auto& tk = a_.mod_.types.get(target).kind;
    if (const auto* s = std::get_if<SignedIntType>(&tk)) {
        if (!fits_signed_bits(val, s->bits)) {
            a_.diag_.report(
                Code::S0004,
                support::format("integer literal {} overflows signed type '{}'",
                            val.to_string(), a_.mod_.types.to_string(target)),
                span);
        }
    } else if (const auto* u = std::get_if<UnsignedIntType>(&tk)) {
        if (!fits_unsigned_bits(val, u->bits)) {
            a_.diag_.report(
                Code::S0004,
                support::format("integer literal {} does not fit unsigned type '{}'",
                            val.to_string(), a_.mod_.types.to_string(target)),
                span);
        }
    }
}

void Constants::require_text(std::string_view text,
                                  source::SourceSpan span)
{
    if (!is_utf8(text))
        a_.report_once(Code::S0040, "a 'str' holds text, and these bytes are not "
                    "UTF-8", span, "write 'b\"...\"' for arbitrary bytes");
}

} // namespace slang::sema
