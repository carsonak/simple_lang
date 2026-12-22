/// @file
/// @brief The generator of valid programs, shared by the files it is split over.

#ifndef SLANG_TESTS_FUZZ_GENERATOR_IMPL_HPP
#define SLANG_TESTS_FUZZ_GENERATOR_IMPL_HPP

#include "generator.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace slang::fuzz::detail {

/// @brief Number of a type in Generator::types_.
using TypeId = std::size_t;

/// @brief Shape of a type.
enum class Shape : std::uint8_t { Bool, Int, Float, Array, Simd, Tuple, Struct, Enum };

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
    TypeId result = 0;
    std::uint64_t cost = 1; ///< Steps that one call takes at most.
};

/// Steps that a program may take.
constexpr std::uint64_t kMostSteps = 300'000;
/// Bytes of source after which only the simplest code is added.
constexpr std::size_t kMostSource = 16'000;
/// How deep expressions are nested.
constexpr unsigned kMostDepth = 3;

/// @brief Writes one program.
class Generator {
public:
    /// @brief Takes the decisions from @p choices.
    explicit Generator(Choices& choices) : choices_(choices) {}

    /// @brief Writes the program.
    /// @return Its source.
    std::string run();

private:
    // Types

    /// @brief Adds the types that need no declaration.
    void make_numbers();

    TypeId any_type() { return choices_.below(static_cast<std::uint32_t>(types_.size())); }

    /// @brief Picks an integer type. Number 1 is `i64`.
    TypeId int_type() { return 1 + choices_.below(16); }

    /// @brief Picks a type that a field of a packed struct can have.
    TypeId packed_part();

    /// @brief Declares a struct or enum, or names an array or tuple.
    void make_type();

    // Values

    __extension__ using Wide = unsigned __int128;

    /// @brief Returns the largest number of an integer type.
    static Wide most_of(const Type& type);

    /// @brief Writes a number in decimal digits.
    static std::string decimal(Wide value, bool negative);

    static std::string most(const Type& type) { return decimal(most_of(type), false); }
    static std::string least(const Type& type) { return decimal(most_of(type) + 1, true); }

    /// @brief Writes a literal of an integer type.
    std::string number(const Type& type);

    /// @brief Finds the places in reach that hold a type: variables and their
    ///        fields, elements, and parts.
    /// @param type Type to look for.
    /// @param to_change Whether the place will be assigned.
    /// @return One of them, or an empty string.
    std::string place(TypeId type, bool to_change);

    /// @brief Adds the places of a type that are in a value.
    /// @param in Type of the value.
    /// @param path How the value is written.
    /// @param type Type to look for.
    /// @param found Receives them.
    /// @param depth How many parts deep @p path is.
    void find_places(TypeId in, const std::string& path, TypeId type,
                     std::vector<std::string>& found, unsigned depth);

    /// @brief Writes an index that is inside an array.
    /// @param length Length of the array.
    /// @param depth How deep the expression is nested.
    std::string index(unsigned length, unsigned depth);

    /// @brief Writes a value of a type.
    /// @param id The type.
    /// @param depth How deep the expression is nested.
    /// @return An expression that can stand wherever an operand can.
    std::string value(TypeId id, unsigned depth = 0);

    /// @brief Writes a value as a literal with values in it.
    std::string literal(TypeId id, unsigned depth);

    /// @brief Writes values separated by commas.
    std::string values(const std::vector<TypeId>& types, unsigned depth);

    /// @brief Writes a value made by an operation, a call, or a block.
    /// @return The expression, or an empty string for "something simpler".
    std::string combine(TypeId id, unsigned depth);

    /// @brief Writes a calculation with operators.
    /// @return The expression, or an empty string when the type has none.
    std::string calculate(TypeId id, unsigned depth);

    /// @brief Compares a number in reach with the result of changing it, as in
    ///        `x + 1 > x`. Optimizers simplify these, and a wrong promise about
    ///        overflow shows only here.
    /// @param id Integer type of the number.
    /// @return The comparison, or an empty string when nothing fits.
    std::string compare_related(TypeId id);

    /// @brief Writes a `match` that gives a value.
    std::string match(TypeId id, unsigned depth);

    /// @brief Writes a call of an earlier function with a result of this type.
    /// @return The call, or an empty string when none fits.
    std::string call(TypeId id, unsigned depth);

    /// @brief Writes the arguments of a call, some of them by name.
    std::string arguments(const Function& f, unsigned depth);

    // Statements

    std::string fresh(std::string_view prefix);

    bool is_full() const { return body_.size() > kMostSource; }

    void line(std::string_view text);

    /// @brief Writes statements in a block of their own.
    /// @param head What stands before the block.
    /// @param repeats How often the block runs at most.
    void block(const std::string& head, std::uint64_t repeats = 1);

    void statements();

    void statement();

    /// @brief Writes the block after an `else`, on the same line.
    void continue_block();

    void declare();

    void assign();

    /// @brief Writes `to += x` with operands small enough for the result to fit,
    ///        or the method that wraps.
    void calculate_into(const std::string& to, TypeId type, std::string_view op);

    /// @brief Returns whether a variable of a type may be declared without a value.
    bool has_zero(TypeId id) const;

    /// @brief Leaves a loop or goes on with it, under a condition.
    void jump();

    /// @brief Writes a loop that counts. The counter cannot be assigned by the
    ///        statements in it, so the loop ends.
    void loop();

    /// @brief Writes a loop with zero, one or many turns. In a coroutine, long
    ///        loops are cut into stretches of 8,192 turns.
    void long_loop();

    /// @brief Writes a block that is the body of a loop.
    void in_loop(const std::string& head, const std::string& counter,
                 std::uint64_t count);

    void loop_over_array();

    void match_statement();

    // Functions

    void make_function();

    /// @brief Writes a small function of two numbers, which `main` calls with
    ///        the numbers at the ends of their type. Most mistakes of an
    ///        optimizer about arithmetic show only there.
    void make_probe();

    /// @brief Makes a format specifier for a value of @p type, or nothing.
    std::string specifier(TypeId type);

    /// @brief Writes `main`, which prints every variable it declares.
    void make_main();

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

} // namespace slang::fuzz::detail

#endif // SLANG_TESTS_FUZZ_GENERATOR_IMPL_HPP
