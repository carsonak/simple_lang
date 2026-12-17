/// @file
/// @brief The generator of valid programs.
///
/// A phase that adds a feature to the language adds it here: a new kind of type
/// in make_type(), of value in value() or calculate(), of statement in
/// statement().

#include "generator.hpp"

#include "specifiers.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <format>
#include <iterator>
#include <optional>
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

namespace {

/// @brief Number of a type in Generator::types_.
using TypeId = std::size_t;

/// @brief Shape of a type.
enum class Shape : std::uint8_t { Bool, Int, Float, Array, Tuple, Struct, Enum };

/// @brief A type that programs can use.
struct Type {
    Shape shape = Shape::Bool;
    std::string name = {};         ///< As written in a program.
    unsigned width = 0;            ///< Bits of a number, or length of an array.
    bool is_signed = false;        ///< Of an integer.
    bool is_packed = false;        ///< Of a struct.
    std::vector<TypeId> parts = {}; ///< Elements or fields, the array's one element.
    std::vector<std::vector<TypeId>> variants = {}; ///< Payloads of an enum.
};

/// @brief A variable in reach.
struct Variable {
    std::string name;
    TypeId type = 0;
    bool can_change = false;
};

/// @brief A parameter of a function.
struct Param {
    std::string name;
    TypeId type = 0;
    bool has_default = false;
};

/// @brief A function that later ones can call.
struct Function {
    std::string name;
    std::vector<Param> params;
    std::optional<TypeId> rest; ///< Type of any number of further arguments.
    TypeId result = 0;
    std::uint64_t cost = 1; ///< Steps that one call takes at most.
};

/// Steps that a program may take.
constexpr std::uint64_t kMostSteps = 300'000;
/// Bytes of source after which only the simplest code is added.
constexpr std::size_t kMostSource = 16'000;
/// How deep expressions are nested.
constexpr unsigned kMostDepth = 3;

/// Parts of every program.
constexpr std::string_view kPrelude =
    R"(fun pick![T](first: bool, a: T, b: T) -> T { if first { return a; } return b; }
fun larger![T: Numeric + Ord](a: T, b: T) -> T { if a > b { return a; } return b; }
struct Both![A, B] { a: A; b: B; fun swap(self: *Self) -> Both![B, A] { return Both![B, A].{ a: self.b, b: self.a }; } }
fun Both![A: Numeric + Ord, B].least(self: *Self, other: A) -> A { if self.a < other { return self.a; } return other; }
)";

/// @brief Writes one program.
class Generator {
public:
    /// @brief Takes the decisions from @p choices.
    explicit Generator(Choices& choices) : choices_(choices) {}

    /// @brief Writes the program.
    /// @return Its source.
    std::string run()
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

private:
    // Types

    /// @brief Adds the types that need no declaration.
    void make_numbers()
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

    TypeId any_type() { return choices_.below(static_cast<std::uint32_t>(types_.size())); }

    /// @brief Picks an integer type. Number 1 is `i64`.
    TypeId int_type() { return 1 + choices_.below(16); }

    /// @brief Picks a type that a field of a packed struct can have.
    TypeId packed_part()
    {
        const TypeId type = any_type();
        return type < scalars_ || types_[type].is_packed ? type : type % scalars_;
    }

    /// @brief Declares a struct or enum, or names an array or tuple.
    void make_type()
    {
        Type type;
        const std::size_t number = types_.size();
        switch (choices_.below(4)) {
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

    // Values

    __extension__ using Wide = unsigned __int128;

    /// @brief Returns the largest number of an integer type.
    static Wide most_of(const Type& type)
    {
        const unsigned size = type.width - (type.is_signed ? 1 : 0);
        return (Wide{1} << (size - 1)) - 1 + (Wide{1} << (size - 1));
    }

    /// @brief Writes a number in decimal digits.
    static std::string decimal(Wide value, bool negative)
    {
        std::string digits;
        do {
            digits.insert(digits.begin(),
                          static_cast<char>('0' + static_cast<int>(value % 10)));
            value /= 10;
        } while (value != 0);
        return (negative ? "-" : "") + digits;
    }

    static std::string most(const Type& type) { return decimal(most_of(type), false); }
    static std::string least(const Type& type) { return decimal(most_of(type) + 1, true); }

    /// @brief Writes a literal of an integer type.
    std::string number(const Type& type)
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

    /// @brief Finds the places in reach that hold a type: variables and their
    ///        fields, elements, and parts.
    /// @param type Type to look for.
    /// @param to_change Whether the place will be assigned.
    /// @return One of them, or an empty string.
    std::string place(TypeId type, bool to_change)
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

    /// @brief Adds the places of a type that are in a value.
    /// @param in Type of the value.
    /// @param path How the value is written.
    /// @param type Type to look for.
    /// @param found Receives them.
    /// @param depth How many parts deep @p path is.
    void find_places(TypeId in, const std::string& path, TypeId type,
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

    /// @brief Writes an index that is inside an array.
    /// @param length Length of the array.
    /// @param depth How deep the expression is nested.
    std::string index(unsigned length, unsigned depth)
    {
        // Only from variables: finding places writes many that are not used.
        if (depth == 0 && !counters_.empty() && choices_.chance(50))
            return std::format("({} as usize) % {}", counters_.back(), length);
        return std::to_string(choices_.below(length));
    }

    /// @brief Writes a value of a type.
    /// @param id The type.
    /// @param depth How deep the expression is nested.
    /// @return An expression that can stand wherever an operand can.
    std::string value(TypeId id, unsigned depth = 0)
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

    /// @brief Writes a value as a literal with values in it.
    std::string literal(TypeId id, unsigned depth)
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

    /// @brief Writes values separated by commas.
    std::string values(const std::vector<TypeId>& types, unsigned depth)
    {
        std::string out;
        for (const TypeId type : types)
            out += (out.empty() ? "" : ", ") + value(type, depth);
        return out;
    }

    /// @brief Writes a value made by an operation, a call, or a block.
    /// @return The expression, or an empty string for "something simpler".
    std::string combine(TypeId id, unsigned depth)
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

    /// @brief Writes a calculation with operators.
    /// @return The expression, or an empty string when the type has none.
    std::string calculate(TypeId id, unsigned depth)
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
        default: {
            constexpr std::array kOperators{"&", "|", "^", "<<", ">>"};
            return std::format("({} {} {})", value(id, depth),
                               kOperators[choices_.below(5)], value(id, depth));
        }
        }
    }

    /// @brief Compares a number in reach with the result of changing it, as in
    ///        `x + 1 > x`. Optimizers simplify these, and a wrong promise about
    ///        overflow shows only here.
    /// @param id Integer type of the number.
    /// @return The comparison, or an empty string when nothing fits.
    std::string compare_related(TypeId id)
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

    /// @brief Writes a `match` that gives a value.
    std::string match(TypeId id, unsigned depth)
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

    /// @brief Writes a call of an earlier function with a result of this type.
    /// @return The call, or an empty string when none fits.
    std::string call(TypeId id, unsigned depth)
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

    /// @brief Writes the arguments of a call, some of them by name.
    std::string arguments(const Function& f, unsigned depth)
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
        // Without names for the others, the rest can follow.
        const bool all_placed = std::ranges::count(f.params, false, &Param::has_default) ==
                                std::ranges::ssize(by_place);
        if (f.rest && all_placed) {
            const std::string more =
                values(std::vector(choices_.below(4), *f.rest), depth);
            if (!more.empty())
                by_place.push_back(choices_.chance(30) ? "...[" + more + "]" : more);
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

    // Statements

    std::string fresh(std::string_view prefix)
    {
        return std::format("{}{}", prefix, names_++);
    }

    bool is_full() const { return body_.size() > kMostSource; }

    void line(std::string_view text)
    {
        body_ += std::string(4 * static_cast<std::size_t>(indent_), ' ');
        body_ += text;
        body_ += '\n';
    }

    /// @brief Writes statements in a block of their own.
    /// @param head What stands before the block.
    /// @param repeats How often the block runs at most.
    void block(const std::string& head, std::uint64_t repeats = 1)
    {
        const std::size_t known = variables_.size();
        line(head + " {");
        ++indent_;
        repeats_ *= repeats;
        statements();
        repeats_ /= repeats;
        --indent_;
        line("}");
        variables_.resize(known);
    }

    void statements()
    {
        for (std::uint32_t i = choices_.below(indent_ == 1 ? 8 : 4); i > 0; --i)
            statement();
    }

    void statement()
    {
        cost_ += repeats_;
        const bool can_nest = indent_ < 4 && !is_full() && cost_ < kMostSteps / 8;
        switch (choices_.below(can_nest ? 11 : 6)) {
        case 0:
        case 1:
        case 2: return declare();
        case 3:
        case 4: return assign();
        case 5: return jump();
        case 6:
            block(std::format("if {}", value(0)));
            body_.pop_back();
            body_ += choices_.below(2) != 0 ? " else" : "";
            if (!body_.ends_with("else")) {
                body_ += '\n';
                return;
            }
            return continue_block();
        case 7: return loop();
        case 8: return loop_over_array();
        case 9: return match_statement();
        default: return block("");
        }
    }

    /// @brief Writes the block after an `else`, on the same line.
    void continue_block()
    {
        const std::size_t known = variables_.size();
        body_ += " {\n";
        ++indent_;
        statements();
        --indent_;
        line("}");
        variables_.resize(known);
    }

    void declare()
    {
        const TypeId type = any_type();
        const bool can_change = choices_.below(3) != 0;
        const std::string name = fresh("v");
        if (has_zero(type) && choices_.chance(15)) {
            line(std::format("var {}: {};", name, types_[type].name));
            variables_.push_back({name, type, true});
            return;
        }
        std::string init = value(type);
        const bool with_type = choices_.below(2) != 0;
        line(std::format("{} {}{} = {};", can_change ? "var" : "const", name,
                         with_type ? ": " + types_[type].name : "", init));
        variables_.push_back({name, type, can_change});
    }

    void assign()
    {
        const TypeId type = any_type();
        const std::string to = place(type, true);
        if (to.empty())
            return declare();
        std::string_view op = "=";
        if (types_[type].shape == Shape::Int) {
            constexpr std::array kOperators{"=",  "+=", "-=",  "*=", "&=",
                                            "|=", "^=", "<<=", ">>="};
            op = kOperators[choices_.below(kOperators.size())];
            if (op == "+=" || op == "-=" || op == "*=")
                return calculate_into(to, type, op);
        } else if (types_[type].shape == Shape::Float) {
            constexpr std::array kOperators{"=", "+=", "-=", "*=", "/="};
            op = kOperators[choices_.below(kOperators.size())];
        }
        line(std::format("{} {} {};", to, op, value(type)));
    }

    /// @brief Writes `to += x` with operands small enough for the result to fit,
    ///        or the method that wraps.
    void calculate_into(const std::string& to, TypeId type, std::string_view op)
    {
        if (choices_.below(2) != 0) {
            line(std::format("{0} = {0}.wrapping_{1}({2});", to,
                             op == "+="   ? "add"
                             : op == "-=" ? "sub"
                                          : "mul",
                             value(type)));
            return;
        }
        line(std::format("{} &= 7;", to));
        if (op == "-=")
            line(std::format("{} |= 8;", to));
        line(std::format("{} {} {} & 7;", to, op, value(type)));
    }

    /// @brief Returns whether a variable of a type may be declared without a value.
    bool has_zero(TypeId id) const
    {
        const Type& type = types_[id];
        if (type.shape == Shape::Enum && !type.variants[0].empty())
            return false;
        return std::ranges::all_of(type.parts,
                                   [this](TypeId part) { return has_zero(part); });
    }

    /// @brief Leaves a loop or goes on with it, under a condition.
    void jump()
    {
        if (loops_ == 0)
            return assign();
        line(std::format("if {} {{ {}; }}", value(0),
                         choices_.below(2) != 0 ? "continue" : "break"));
    }

    /// @brief Writes a loop that counts. The counter cannot be assigned by the
    ///        statements in it, so the loop ends.
    void loop()
    {
        const std::uint32_t count = choices_.below(8);
        const std::string i = fresh("n");
        const std::string_view type = types_[int_type()].name;
        std::string head;
        switch (choices_.below(3)) {
        case 0:
            head = std::format("for {} <- (0 as {})..{}", i, type, count);
            break;
        case 1:
            head = std::format("for var {0}: {1} = 0; {0} < {2}; {0} += 1", i, type,
                               count);
            break;
        default:
            head = std::format("for var {0}: {1} = {2}; {0} > 0; {0} -= 1", i, type,
                               count);
            break;
        }
        in_loop(head, i, count);
    }

    /// @brief Writes a block that is the body of a loop.
    void in_loop(const std::string& head, const std::string& counter,
                 std::uint64_t count)
    {
        counters_.push_back(counter);
        ++loops_;
        block(head, std::max<std::uint64_t>(count, 1));
        --loops_;
        counters_.pop_back();
    }

    void loop_over_array()
    {
        const TypeId type = any_type();
        if (types_[type].shape != Shape::Array)
            return loop();
        const std::string i = fresh("n");
        const std::string item = fresh("v");
        const std::string array = fresh("v");
        line(std::format("const {} = {};", array, value(type)));
        variables_.push_back({array, type, false});
        variables_.push_back({item, types_[type].parts[0], false});
        in_loop(std::format("for {}, {} <- {}", i, item, array), i,
                types_[type].width);
        variables_.pop_back();
    }

    void match_statement()
    {
        std::vector<TypeId> enums;
        for (TypeId id = scalars_; id < types_.size(); ++id) {
            if (types_[id].shape == Shape::Enum)
                enums.push_back(id);
        }
        if (enums.empty())
            return block("");
        const TypeId on =
            enums[choices_.below(static_cast<std::uint32_t>(enums.size()))];
        const Type type = types_[on];
        line(std::format("match {} {{", value(on)));
        ++indent_;
        for (std::size_t v = 0; v < type.variants.size(); ++v) {
            const std::size_t known = variables_.size();
            std::string names;
            for (const TypeId part : type.variants[v]) {
                const std::string name = fresh("m");
                names += (names.empty() ? "" : ", ") + name;
                variables_.push_back({name, part, false});
            }
            if (!names.empty())
                names = "(" + names + ")";
            block(std::format("{}.V{}{} =>", type.name, v, names));
            variables_.resize(known);
        }
        --indent_;
        line("}");
    }

    // Functions

    void make_function()
    {
        Function f{.name = fresh("f"),
                   .params = {},
                   .rest = {},
                   .result = any_type()};
        variables_.clear();
        cost_ = 1;
        std::string params;
        bool has_default = false;
        for (std::uint32_t i = choices_.below(4); i > 0; --i) {
            has_default = has_default || choices_.chance(25);
            f.params.push_back({fresh("p"), any_type(), has_default});
            const Param& p = f.params.back();
            params += std::format("{}{}: {}", params.empty() ? "" : ", ", p.name,
                                  types_[p.type].name);
            if (has_default)
                params += " = " + value(p.type, kMostDepth - 1);
        }
        for (const Param& p : f.params)
            variables_.push_back({p.name, p.type, false});
        if (choices_.chance(25)) {
            f.rest = any_type();
            params += std::format("{}...rest: []{}", params.empty() ? "" : ", ",
                                  types_[*f.rest].name);
        }
        // Where it is not inlined, the optimizer cannot know the arguments.
        if (choices_.below(2) != 0)
            line("@[noinline]");
        line(std::format("fun {}({}) -> {} {{", f.name, params,
                         types_[f.result].name));
        ++indent_;
        if (f.rest) {
            const std::string last = fresh("v");
            line(std::format("var {}: {} = {};", last, types_[*f.rest].name,
                             literal(*f.rest, kMostDepth)));
            line(std::format("for x <- rest {{ {} = x; }}", last));
            variables_.push_back({last, *f.rest, true});
        }
        statements();
        line(std::format("return {};", value(f.result)));
        --indent_;
        line("}");
        f.cost = cost_ + 1;
        functions_.push_back(std::move(f));
    }

    /// @brief Writes a small function of two numbers, which `main` calls with
    ///        the numbers at the ends of their type. Most mistakes of an
    ///        optimizer about arithmetic show only there.
    void make_probe()
    {
        const TypeId id = int_type();
        const Type& type = types_[id];
        const std::string name = fresh("e");
        variables_ = {{"x", id, false}, {"y", id, false}};
        line("@[noinline]");
        line(std::format("fun {0}(x: {1}, y: {1}) -> ({1}, bool, bool) {{ "
                         "return ({2}, {3}, {4}); }}",
                         name, type.name, calculate(id, kMostDepth - 1),
                         compare_related(id), calculate(0, kMostDepth - 1)));
        const std::vector<std::string> ends =
            type.is_signed
                ? std::vector<std::string>{"0", "1", "-1", least(type), most(type)}
                : std::vector<std::string>{"0", "1", most(type)};
        for (const std::string& x : ends) {
            for (const std::string& y : ends)
                probes_ += std::format("    println(f\"{{{}({}, {})}}\");\n",
                                       name, x, y);
        }
    }

    /// @brief Makes a format specifier for a value of @p type, or nothing.
    std::string specifier(TypeId type)
    {
        const Shape shape = types_[type].shape;
        return make_specifier(choices_, shape == Shape::Int ? Formatted::Integer
                                        : shape == Shape::Float
                                            ? Formatted::Fraction
                                            : Formatted::Other);
    }

    /// @brief Writes `main`, which prints every variable it declares.
    void make_main()
    {
        variables_.clear();
        cost_ = 1;
        line("fun main() {");
        ++indent_;
        for (std::uint32_t i = 1 + choices_.below(10); i > 0; --i)
            statement();
        // More than one call, or the arguments would be known in the function
        for (int call = 0; call < 4; ++call) {
            for (const Function& f : functions_) {
                if (cost_ + f.cost > kMostSteps)
                    continue;
                cost_ += f.cost;
                line(std::format("println(f\"{{{}({}){}}}\");", f.name,
                                 arguments(f, kMostDepth - 1),
                                 specifier(f.result)));
            }
        }
        body_ += probes_;
        for (const Variable& v : variables_)
            line(std::format("println(f\"{{{}{}}}\");", v.name,
                             specifier(v.type)));
        --indent_;
        line("}");
    }

    Choices& choices_;
    std::string declarations_;
    std::string body_;
    std::string probes_; ///< Statements of `main` that call the probes.
    std::vector<Type> types_;
    std::size_t scalars_ = 0; ///< Types before this one are single values.
    std::vector<Variable> variables_;
    std::vector<std::string> counters_; ///< Of the loops around, innermost last.
    std::vector<Function> functions_;
    std::uint64_t cost_ = 0;    ///< Steps of the current function so far.
    std::uint64_t repeats_ = 1; ///< How often the current block runs at most.
    unsigned indent_ = 0;
    unsigned loops_ = 0;
    unsigned names_ = 0;
};

} // namespace

std::string generate_program(Choices& choices)
{
    return Generator(choices).run();
}

} // namespace slang::fuzz
