/// @file
/// @brief The generator of valid programs.
///
/// A phase that adds a feature to the language adds it here: a new kind of type
/// in make_type(), of value in value() or calculate(), of statement in
/// statement().

#include "generator.hpp"
#include "generator_impl.hpp"

#include "specifiers.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <format>
#include <iterator>
#include <string_view>
#include <utility>
#include <vector>

namespace slang::fuzz {

std::uint64_t Choices::bits(std::size_t bytes)
{
    std::uint64_t value = 0;
    for (std::size_t i = 0; i < bytes && !empty(); ++i)
        value = value << 8U | bytes_[at_++];
    return value;
}

std::uint32_t Choices::below(std::uint32_t count)
{
    if (count <= 1)
        return 0;
    return static_cast<std::uint32_t>(bits(count <= 256 ? 1 : 4) % count);
}

bool Choices::chance(std::uint32_t percent)
{
    return !empty() && below(100) >= 100 - percent;
}

namespace detail {

namespace {

/// Parts of every program.
constexpr std::string_view kPrelude =
    R"(fun pick![T](first: bool, a: T, b: T) -> T { if first { return a; } return b; }
fun larger![T: Numeric + Ord](a: T, b: T) -> T { if a > b { return a; } return b; }
struct Both![A, B] { a: A; b: B; fun swap(self: *Self) -> Both![B, A] { return Both![B, A].{ a: self.b, b: self.a }; } }
fun Both![A: Numeric + Ord, B].least(self: *Self, other: A) -> A { if self.a < other { return self.a; } return other; }
)";

} // namespace

std::string Generator::run()
{
    make_numbers();
    for (std::uint32_t i = choices_.below(6); i > 0; --i)
        make_type();
    for (std::uint32_t i = choices_.below(5); i > 0; --i)
        make_function();
    for (int i = 0; i < 4; ++i)
        make_probe();
    make_main();
    return std::string(kPrelude) + declarations_ + body_;
}

void Generator::make_numbers()
{
    types_.push_back({.shape = Shape::Bool, .name = "bool"});
    for (const unsigned width : {64U, 8U, 16U, 24U, 32U, 37U, 100U, 128U}) {
        types_.push_back({.shape = Shape::Int,
                          .name = std::format("i{}", width),
                          .width = width,
                          .is_signed = true});
        types_.push_back({.shape = Shape::Int,
                          .name = std::format("u{}", width),
                          .width = width});
    }
    types_.push_back({.shape = Shape::Float, .name = "f64", .width = 64});
    types_.push_back({.shape = Shape::Float, .name = "f32", .width = 32});
    scalars_ = types_.size();
}

TypeId Generator::packed_part()
{
    const TypeId type = any_type();
    return type < scalars_ || types_[type].is_packed ? type : type % scalars_;
}

void Generator::make_type()
{
    Type type;
    const std::size_t number = types_.size();
    switch (choices_.below(5)) {
    case 0: {
        type.shape = Shape::Struct;
        type.name = std::format("S{}", number);
        type.is_packed = choices_.chance(40);
        declarations_ += std::format("{}struct {} {{ ",
                                     type.is_packed ? "packed " : "", type.name);
        for (std::uint32_t i = 0, n = 1 + choices_.below(4); i < n; ++i) {
            type.parts.push_back(type.is_packed ? packed_part() : any_type());
            declarations_ +=
                std::format("f{}: {}; ", i, types_[type.parts.back()].name);
        }
        declarations_ += "}\n";
        break;
    }
    case 1: {
        type.shape = Shape::Enum;
        type.name = std::format("E{}", number);
        declarations_ += std::format("enum {} {{ ", type.name);
        for (std::uint32_t i = 0, n = 2 + choices_.below(3); i < n; ++i) {
            std::vector<TypeId> payload(choices_.below(3));
            declarations_ += std::format("{}V{}", i == 0 ? "" : ", ", i);
            for (std::size_t p = 0; p < payload.size(); ++p) {
                payload[p] = any_type();
                declarations_ += (p == 0 ? "(" : ", ") + types_[payload[p]].name;
            }
            declarations_ += payload.empty() ? "" : ")";
            type.variants.push_back(std::move(payload));
        }
        declarations_ += " }\n";
        break;
    }
    case 2:
        type.shape = Shape::Array;
        type.width = 1 + choices_.below(6);
        type.parts = {any_type()};
        type.name = std::format("[{}]{}", type.width, types_[type.parts[0]].name);
        break;
    case 3: {
        type.shape = Shape::Simd;
        constexpr std::array<unsigned, 4> kLanes{2, 4, 8, 16};
        type.width = kLanes[choices_.below(kLanes.size())];
        std::vector<TypeId> valid_elems;
        for (TypeId tid = 1; tid < scalars_; ++tid) {
            const Type& st = types_[tid];
            if (st.shape == Shape::Float ||
                (st.shape == Shape::Int &&
                 (st.width == 8 || st.width == 16 || st.width == 32 ||
                  st.width == 64)))
                valid_elems.push_back(tid);
        }
        const TypeId elem =
            valid_elems[choices_.below(static_cast<std::uint32_t>(valid_elems.size()))];
        type.parts = {elem};
        type.name = std::format("Simd![{}, {}]", types_[elem].name, type.width);
        break;
    }
    default:
        type.shape = Shape::Tuple;
        type.parts = {any_type(), any_type()};
        type.name = std::format("({}, {})", types_[type.parts[0]].name,
                                types_[type.parts[1]].name);
        break;
    }
    // Copying a value is a step too, so it must stay small.
    if (type.name.size() < 80)
        types_.push_back(std::move(type));
}

Generator::Wide Generator::most_of(const Type& type)
{
    const unsigned size = type.width - (type.is_signed ? 1 : 0);
    return (Wide{1} << (size - 1)) - 1 + (Wide{1} << (size - 1));
}

std::string Generator::decimal(Wide value, bool negative)
{
    std::string digits;
    do {
        digits.insert(digits.begin(),
                      static_cast<char>('0' + static_cast<int>(value % 10)));
        value /= 10;
    } while (value != 0);
    return (negative ? "-" : "") + digits;
}

std::string Generator::number(const Type& type)
{
    const unsigned size = type.width - (type.is_signed ? 1 : 0);
    const Wide most = most_of(type);
    Wide value = 0;
    bool negative = false;
    switch (choices_.below(6)) {
    case 0: value = choices_.below(4); break;
    case 1: value = most; break;
    case 2:
        value = type.is_signed ? most + 1 : most - 1;
        negative = type.is_signed;
        break;
    case 3: value = Wide{1} << choices_.below(size); break;
    case 4:
        value = choices_.below(16);
        negative = type.is_signed && value != 0;
        break;
    default:
        value = (Wide{choices_.bits(8)} << 64U | choices_.bits(8)) & most;
        break;
    }
    return decimal(value, negative);
}

std::string Generator::place(TypeId type, bool to_change)
{
    std::vector<std::string> found;
    for (const Variable& v : variables_) {
        if (v.can_change || !to_change)
            find_places(v.type, v.name, type, found, 0);
    }
    if (found.empty())
        return {};
    return found[choices_.below(static_cast<std::uint32_t>(found.size()))];
}

void Generator::find_places(TypeId in, const std::string& path, TypeId type,
                            std::vector<std::string>& found, unsigned depth)
{
    if (in == type)
        found.push_back(path);
    const Type& t = types_[in];
    if (depth == 3)
        return;
    if (t.shape == Shape::Array) {
        find_places(t.parts[0],
                    std::format("{}[{}]", path, index(t.width, depth)), type,
                    found, depth + 1);
    } else if (t.shape == Shape::Struct || t.shape == Shape::Tuple) {
        for (std::size_t i = 0; i < t.parts.size(); ++i)
            find_places(t.parts[i],
                        std::format("{}.{}{}", path,
                                    t.shape == Shape::Struct ? "f" : "", i),
                        type, found, depth + 1);
    }
}

std::string Generator::index(unsigned length, unsigned depth)
{
    // Only from variables: finding places writes many that are not used.
    if (depth == 0 && !counters_.empty() && choices_.chance(50))
        return std::format("({} as usize) % {}", counters_.back(), length);
    return std::to_string(choices_.below(length));
}

std::string Generator::value(TypeId id, unsigned depth)
{
    if (const bool simple = depth >= kMostDepth || choices_.empty() || is_full();
        !simple) {
        const std::string inner = combine(id, depth + 1);
        if (!inner.empty())
            return inner;
    }
    if (choices_.below(3) != 0) {
        if (std::string found = place(id, false); !found.empty())
            return found;
    }
    return literal(id, depth + 1);
}

std::string Generator::literal(TypeId id, unsigned depth)
{
    const Type type = types_[id];
    switch (type.shape) {
    case Shape::Bool: return choices_.below(2) != 0 ? "true" : "false";
    case Shape::Int: return std::format("({} as {})", number(type), type.name);
    case Shape::Float: {
        constexpr std::array kFloats{"0.0", "1.0", "-1.5", "0.1", "1e30", "3e-5"};
        return std::format("({} as {})",
                           kFloats[choices_.below(kFloats.size())], type.name);
    }
    case Shape::Array: {
        if (choices_.chance(30))
            return std::format("[{}; {}]", value(type.parts[0], depth),
                               type.width);
        return "[" + values(std::vector(type.width, type.parts[0]), depth) + "]";
    }
    case Shape::Simd: {
        if (choices_.below(2) != 0)
            return std::format("{}.splat({})", type.name,
                               value(type.parts[0], depth));
        return std::format(
            "{}.from_array([{}])", type.name,
            values(std::vector(type.width, type.parts[0]), depth));
    }
    case Shape::Tuple: return "(" + values(type.parts, depth) + ")";
    case Shape::Struct: {
        std::string out = type.name + ".{ ";
        for (std::size_t i = 0; i < type.parts.size(); ++i)
            out += std::format("{}f{}: {}", i == 0 ? "" : ", ", i,
                               value(type.parts[i], depth));
        return out + " }";
    }
    case Shape::Enum: {
        const auto v = choices_.below(static_cast<std::uint32_t>(type.variants.size()));
        std::string out = std::format("{}.V{}", type.name, v);
        if (!type.variants[v].empty())
            out += "(" + values(type.variants[v], depth) + ")";
        return out;
    }
    }
    std::abort();
}

std::string Generator::values(const std::vector<TypeId>& types, unsigned depth)
{
    std::string out;
    for (const TypeId type : types)
        out += (out.empty() ? "" : ", ") + value(type, depth);
    return out;
}

std::string Generator::combine(TypeId id, unsigned depth)
{
    const std::string& name = types_[id].name;
    switch (choices_.below(10)) {
    case 0: return {};
    case 1:
        return std::format("(if {} {{ yield {}; }} else {{ yield {}; }})",
                           value(0, depth), value(id, depth), value(id, depth));
    case 2: return match(id, depth);
    case 3: return call(id, depth);
    case 4:
        return std::format("pick![{}]({}, {}, {})", name, value(0, depth),
                           value(id, depth), value(id, depth));
    case 5: {
        const TypeId other = any_type();
        return std::format("Both![{0}, {1}].{{ a: {2}, b: {3} }}.swap().b",
                           name, types_[other].name, value(id, depth),
                           value(other, depth));
    }
    default: return calculate(id, depth);
    }
}

std::string Generator::calculate(TypeId id, unsigned depth)
{
    const Type type = types_[id];
    if (type.shape == Shape::Bool) {
        if (choices_.below(3) == 0) {
            constexpr std::array kLogic{"and", "or"};
            return std::format("({} {} {})", value(id, depth),
                               kLogic[choices_.below(2)], value(id, depth));
        }
        if (choices_.below(5) == 0)
            return std::format("(not {})", value(id, depth));
        if (choices_.below(3) == 0) {
            if (std::string related = compare_related(int_type()); !related.empty())
                return related;
        }
        const TypeId side = choices_.below(static_cast<std::uint32_t>(scalars_));
        constexpr std::array kCompare{"==", "!=", "<", "<=", ">", ">="};
        return std::format(
            "({} {} {})", value(side, depth),
            kCompare[choices_.below(side == 0 ? 2 : 6)], value(side, depth));
    }
    if (type.shape == Shape::Float) {
        constexpr std::array kOperators{"+", "-", "*", "/"};
        switch (choices_.below(6)) {
        case 4:
            return std::format("({} as {})", value(int_type(), depth), type.name);
        case 5: return std::format("(-{})", value(id, depth));
        default:
            return std::format("({} {} {})", value(id, depth),
                               kOperators[choices_.below(4)], value(id, depth));
        }
    }
    if (type.shape == Shape::Simd) {
        const Type& elem = types_[type.parts[0]];
        if (elem.shape == Shape::Float) {
            constexpr std::array kOps{"+", "-", "*", "/"};
            switch (choices_.below(7)) {
            case 4: return std::format("(-{})", value(id, depth));
            case 5:
                return std::format("{}.set({}, {})", value(id, depth),
                                   choices_.below(type.width),
                                   value(type.parts[0], depth));
            case 6: {
                std::string mask;
                for (unsigned i = 0; i < type.width; ++i)
                    mask += std::format("{}{}", i == 0 ? "" : ", ",
                                        choices_.below(type.width * 2));
                return std::format("{}.shuffle({}, [{}])", value(id, depth),
                                   value(id, depth), mask);
            }
            default:
                return std::format("({} {} {})", value(id, depth),
                                   kOps[choices_.below(4)], value(id, depth));
            }
        }
        const auto small_vec = [&] {
            return std::format("({} & {}.splat(7 as {}))", value(id, depth),
                               type.name, elem.name);
        };
        switch (choices_.below(10)) {
        case 0: return std::format("(~{})", value(id, depth));
        case 1: return std::format("{}.wrapping_neg()", value(id, depth));
        case 2: {
            constexpr std::array kMethods{"add", "sub", "mul"};
            return std::format("{}.wrapping_{}({})", value(id, depth),
                               kMethods[choices_.below(3)], value(id, depth));
        }
        case 3:
            return std::format("({} {} {})", small_vec(),
                               choices_.below(2) != 0 ? "+" : "*", small_vec());
        case 4:
            return std::format("{}.set({}, {})", value(id, depth),
                               choices_.below(type.width),
                               value(type.parts[0], depth));
        case 5: {
            std::string mask;
            for (unsigned i = 0; i < type.width; ++i)
                mask += std::format("{}{}", i == 0 ? "" : ", ",
                                    choices_.below(type.width * 2));
            return std::format("{}.shuffle({}, [{}])", value(id, depth),
                               value(id, depth), mask);
        }
        default: {
            constexpr std::array kOps{"&", "|", "^", "<<", ">>"};
            return std::format("({} {} {})", value(id, depth),
                               kOps[choices_.below(5)], value(id, depth));
        }
        }
    }
    if (type.shape != Shape::Int)
        return {};
    // Results that do not fit stop a checked build, so `+` and the like get
    // small operands, and the methods get any.
    const auto small = [&] { return std::format("({} & 7)", value(id, depth)); };
    switch (choices_.below(20)) {
    case 0: return std::format("(~{})", value(id, depth));
    case 1: return std::format("{}.wrapping_neg()", value(id, depth));
    case 2:
    case 3: {
        // Any scalar converts to an integer.
        const TypeId from = choices_.below(static_cast<std::uint32_t>(scalars_));
        return std::format("({} as {})", value(from, depth), type.name);
    }
    case 4: return std::format("({} ** {})", small(), choices_.below(3));
    case 5:
        return std::format("larger![{}]({}, {})", type.name, value(id, depth),
                           value(id, depth));
    case 6:
        // Neither 0 nor -1.
        return std::format("({} / ({} | 2 & 3))", value(id, depth), small());
    case 7:
        // An odd number is not 0.
        return std::format("({} % ({} | 1))", value(id, depth),
                           value(id, depth));
    case 8:
        return std::format("({} {} {})", small(),
                           choices_.below(2) != 0 ? "+" : "*", small());
    case 9: return std::format("(({} | 8) - {})", small(), small());
    case 10: {
        constexpr std::array kMethods{"add", "sub", "mul"};
        return std::format("{}.wrapping_{}({})", value(id, depth),
                           kMethods[choices_.below(3)], value(id, depth));
    }
    case 11:
    case 12: {
        constexpr std::array kMethods{"add", "sub", "mul", "div"};
        return std::format("{}.checked_{}({}).unwrap_or({})",
                           value(id, depth), kMethods[choices_.below(4)],
                           value(id, depth), value(id, depth));
    }
    case 13:
        return std::format("{}.checked_neg().unwrap_or({})",
                           value(id, depth), value(id, depth));
    case 14:
        return std::format("{}.checked_as![{}]().unwrap_or({})",
                           value(int_type(), depth), type.name,
                           value(id, depth));
    case 15: {
        const TypeId other = any_type();
        return std::format("Both![{0}, {1}].{{ a: {2}, b: {3} }}.least({4})",
                           type.name, types_[other].name, value(id, depth),
                           value(other, depth), value(id, depth));
    }
    case 16:
        return std::format("{}.{}({})", value(id, depth),
                           choices_.below(2) != 0 ? "rotl" : "rotr",
                           value(id, depth));
    default: {
        constexpr std::array kOperators{"&", "|", "^", "<<", ">>"};
        return std::format("({} {} {})", value(id, depth),
                           kOperators[choices_.below(5)], value(id, depth));
    }
    }
}

std::string Generator::compare_related(TypeId id)
{
    const std::string x = place(id, false);
    if (x.empty())
        return {};
    const std::string& name = types_[id].name;
    const std::string by = std::format("({} as {})", 1 + choices_.below(3), name);
    constexpr std::array kCompare{">", "<", ">=", "<=", "==", "!="};
    const std::string_view compare = kCompare[choices_.below(6)];
    switch (choices_.below(5)) {
    case 0: return std::format("({}.wrapping_add({}) {} {})", x, by, compare, x);
    case 1: return std::format("({}.wrapping_sub({}) {} {})", x, by, compare, x);
    case 2: return std::format("({0}.wrapping_mul({1}) / {1} {2} {0})", x, by, compare);
    case 3: return std::format("({}.wrapping_neg() {} {})", x, compare, by);
    default: return std::format("(({0} << {1}) >> {1} {2} {0})", x, by, compare);
    }
}

std::string Generator::match(TypeId id, unsigned depth)
{
    const TypeId on = any_type();
    const Type type = types_[on];
    std::string out = std::format("(match {} {{ ", value(on, depth));
    if (type.shape == Shape::Enum) {
        const std::size_t known = variables_.size();
        for (std::size_t v = 0; v < type.variants.size(); ++v) {
            out += std::format("{}{}.V{}", v == 0 ? "" : ", ", type.name, v);
            std::string names;
            for (const TypeId part : type.variants[v]) {
                const std::string name = fresh("m");
                names += (names.empty() ? "" : ", ") + name;
                variables_.push_back({name, part, false});
            }
            if (!names.empty())
                out += "(" + names + ")";
            out += " => " + value(id, depth);
            variables_.resize(known);
        }
    } else if (type.shape == Shape::Int) {
        // Different small numbers, then everything else
        for (std::uint32_t i = 0, n = choices_.below(4); i < n; ++i)
            out += std::format("{} => {}, ", i, value(id, depth));
        out += "_ => " + value(id, depth);
    } else if (type.shape == Shape::Bool) {
        out += std::format("true => {}, false => {}", value(id, depth),
                           value(id, depth));
    } else {
        return {};
    }
    return out + " })";
}

std::string Generator::call(TypeId id, unsigned depth)
{
    std::vector<const Function*> fitting;
    for (const Function& f : functions_) {
        if (f.result == id && (cost_ + f.cost) * repeats_ <= kMostSteps)
            fitting.push_back(&f);
    }
    if (fitting.empty())
        return {};
    const Function& f =
        *fitting[choices_.below(static_cast<std::uint32_t>(fitting.size()))];
    cost_ += f.cost * repeats_;
    return std::format("{}({})", f.name, arguments(f, depth));
}

std::string Generator::arguments(const Function& f, unsigned depth)
{
    std::vector<std::string> by_place;
    std::vector<std::string> by_name;
    bool takes_names = false;
    for (const Param& p : f.params) {
        if (p.has_default && choices_.below(2) == 0)
            continue;
        takes_names = takes_names || p.has_default || choices_.chance(20);
        if (takes_names)
            by_name.push_back(std::format("{}: {}", p.name, value(p.type, depth)));
        else
            by_place.push_back(value(p.type, depth));
    }
    for (std::size_t i = by_name.size(); i > 1; --i)
        std::swap(by_name[i - 1],
                  by_name[choices_.below(static_cast<std::uint32_t>(i))]);
    std::string out;
    for (const auto& list : {by_place, by_name}) {
        for (const std::string& argument : list)
            out += (out.empty() ? "" : ", ") + argument;
    }
    return out;
}

std::string Generator::fresh(std::string_view prefix)
{
    return std::format("{}{}", prefix, names_++);
}

} // namespace detail

std::string generate_program(Choices& choices)
{
    return detail::Generator(choices).run();
}

} // namespace slang::fuzz
