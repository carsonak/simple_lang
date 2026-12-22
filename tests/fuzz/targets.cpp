/// @file
/// @brief Implementation of the checks that the fuzzers make.

#include "targets.hpp"

#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <functional>
#include <iterator>
#include <sstream>
#include <system_error>
#include <utility>
#include <vector>

#include "slang/driver/driver.hpp"
#include "slang/support/process.hpp"

namespace slang::fuzz {

namespace {

namespace fs = std::filesystem;

/// Time for one program. They end after a bounded number of steps.
constexpr std::chrono::seconds kTimeout{60};

/// @brief What happened to a program.
struct Outcome {
    support::ProcessResult result; ///< How it ended.
    std::string failure;           ///< Why it counts as wrong, or empty.
};

/// @brief Runs a command that must succeed.
/// @param args Program and arguments.
/// @param input Its standard input.
/// @return What it did.
Outcome run(std::vector<std::string> args, const std::string& input)
{
    std::string command;
    for (const std::string& arg : args)
        command += (command.empty() ? "" : " ") + arg;
    auto result = support::run_process(
        {.args = std::move(args), .input = input, .timeout = kTimeout});
    if (!result)
        return {.result = {}, .failure = command + ": " + result.error()};
    Outcome outcome{.result = *std::move(result), .failure = {}};
    if (!outcome.result.succeeded())
        outcome.failure = std::format("{}: {}\n{}", command,
                                      outcome.result.describe(),
                                      outcome.result.err);
    return outcome;
}

/// @brief Compares what a program printed with what it should print.
/// @param how How it was built.
/// @param out What it printed.
/// @param expected What it printed without optimization.
/// @return The first line that differs, or an empty string.
std::string compare(std::string_view how, const std::string& out,
                    const std::string& expected)
{
    if (out == expected)
        return {};
    std::istringstream is(out);
    std::istringstream want(expected);
    std::string a;
    std::string b;
    for (int number = 1;; ++number) {
        const bool more_a = static_cast<bool>(std::getline(is, a));
        const bool more_b = static_cast<bool>(std::getline(want, b));
        if (!more_a && !more_b)
            return std::format("{}: the output differs in its end", how);
        if (a != b || more_a != more_b)
            return std::format("{}: line {} of the output differs\n"
                               "  -O0: {}\n  now: {}",
                               how, number, b, a);
    }
}

/// @brief Picks one program in sixteen, always the same.
/// @param source The program.
/// @return Whether it gets the slow checks too.
bool is_sixteenth(const std::string& source)
{
    return std::hash<std::string>{}(source) % 16 == 0;
}

/// @brief Returns the compiler to start for a program.
///
/// That of this build has checks inside, which take most of the time. The
/// environment variable `SLANG_FUZZ_FAST_SLANGC` names a quicker one for most
/// programs.
/// @param source The program.
/// @return Its path.
std::string compiler_for(const std::string& source)
{
    const char* fast = std::getenv("SLANG_FUZZ_FAST_SLANGC");
    return fast != nullptr && *fast != '\0' && !is_sixteenth(source)
               ? fast
               : SLANG_FUZZ_SLANGC;
}

/// @brief Builds an executable and runs it.
/// @param flags How to build it.
/// @param source The program.
/// @return How the compiler ended if it failed, otherwise the program.
Outcome build_and_run(std::vector<std::string> flags, const std::string& source)
{
    const fs::path exe = fs::temp_directory_path() /
                         ("slang_fuzz_" + std::to_string(::getpid()));
    // Generated programs declare more than they use.
    flags.insert(flags.begin(), {compiler_for(source), "build", "--allow-unused"});
    flags.insert(flags.end(), {"-o", exe.string(), "-"});
    auto outcome = run(std::move(flags), source);
    if (outcome.failure.empty())
        outcome = run({exe.string()}, {});
    std::error_code ec;
    fs::remove(exe, ec);
    return outcome;
}

/// @brief Splits a text into tokens, each with the blanks before it.
/// @param text Any text.
/// @return Parts that together are the text.
std::vector<std::string_view> split_tokens(std::string_view text)
{
    const auto is_word = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9') || c == '_';
    };
    constexpr std::array<std::string_view, 12> kLong{
        "<<=", ">>=", "**=", "..", "=>", "->", "<-", "==", "!=", "<=", "<<", "**"};
    std::vector<std::string_view> tokens;
    while (!text.empty()) {
        std::size_t end =
            std::min(text.find_first_not_of(" \t\r\n"), text.size());
        if (end < text.size() && is_word(text[end])) {
            while (end < text.size() && is_word(text[end]))
                ++end;
        } else if (end < text.size() && (text[end] == '"' || text[end] == '\'')) {
            const char quote = text[end++];
            while (end < text.size() && text[end] != quote && text[end] != '\n')
                end += text[end] == '\\' && end + 1 < text.size() ? 2 : 1;
            end = std::min(end + 1, text.size());
        } else if (end < text.size()) {
            const auto found = std::ranges::find_if(kLong, [&](auto s) {
                return text.substr(end).starts_with(s);
            });
            end += found == kLong.end() ? 1 : found->size();
        }
        tokens.push_back(text.substr(0, end));
        text.remove_prefix(end);
    }
    return tokens;
}

/// @brief Tells roughly what a token is.
/// @param token Token from split_tokens(), with the blanks before it.
/// @return Letter for a name or keyword, `0` for a number, otherwise its first
///         character.
char token_class(std::string_view token)
{
    const std::size_t start = token.find_first_not_of(" \t\r\n");
    if (start == std::string_view::npos)
        return ' ';
    const char c = token[start];
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_')
        return 'a';
    return c >= '0' && c <= '9' ? '0' : c;
}

/// Tokens that a text may lack.
constexpr std::array<std::string_view, 63> kTokens{
    " and", " as", " break", " const", " continue", " cor", " else",
    " enum", " false", " finally", " for", " fun", " if", " import",
    " interface", " match", " move", " mut", " not", " or", " packed", " pub",
    " region", " return", " self", " Self", " struct", " then", " true",
    " type", " var", " wait", " yield", "!", "[", "]", "(", ")", "{", "}", ";",
    ",", ".", ".&", ".*", ".&mut", "?", ":", " _", " =>", " ->", " <-", "..",
    " i64", " u8", " f64", " str", " bool", " String", " Any", " 0", " -1",
    " 99999999999999999999"};

/// @brief Finds the code of the runtime error that ended a program.
/// @param outcome What the program did.
/// @return Such as `RT0010`, or an empty string.
std::string trap_code(const Outcome& outcome)
{
    const std::string& err = outcome.result.err;
    const std::size_t at = err.find("panic[RT");
    return at == std::string::npos ? std::string{} : err.substr(at + 6, 6);
}

/// @brief Runs the compiler in this process.
/// @param command What to do.
/// @param text The program.
/// @param out Receives what it prints.
/// @param err Receives errors.
/// @param emit What `build` makes.
/// @return Its exit status.
int compile(driver::Command command, const std::string& text, std::ostream& out,
            std::ostream& err, driver::Emit emit = driver::Emit::Exe)
{
    driver::DriverOptions options;
    options.command = command;
    options.allow_unused = true; // Generated programs declare more than they use.
    options.emit = emit;
    options.std_path = SLANG_SOURCE_STD_DIR;
    // Without the lines of the input, which may look like an error.
    options.error_format = diag::ErrorFormat::Short;
    options.input_files = {"-"};
    std::istringstream in(text);
    return driver::Driver(options).run(in, out, err);
}

} // namespace

bool is_accepted(const std::string& source)
{
    std::ostringstream out;
    std::ostringstream err;
    return compile(driver::Command::Check, source, out, err) == 0;
}

std::string check_references(const std::string& source)
{
    auto plain = run({compiler_for(source), "run", "-O0", "-"}, source);
    const std::string code = trap_code(plain);
    // An index, a key, a slice, a RefCell lent twice, or 'panic'. The others say that
    // the compiler let something through.
    constexpr std::array<std::string_view, 7> kAllowed{"RT0010", "RT0011", "RT0012",
                                                       "RT0013", "RT0014", "RT0019",
                                                       "RT0020"};
    if (!plain.failure.empty() && std::ranges::find(kAllowed, code) == kAllowed.end())
        return plain.failure;
    // What Num.drop leaves behind, also after a few additions
    if (plain.result.out.contains("\n-9"))
        return "read a value that is gone";
    for (const std::string_view flag : {"-O3", "--asan"}) {
        auto other = build_and_run({std::string(flag)}, source);
        if (trap_code(other) != code || (code.empty() && !other.failure.empty()))
            return std::format("{}: {}\n-O0 ended with '{}'", flag,
                               other.failure, code);
        if (std::string wrong =
                compare(flag, other.result.out, plain.result.out);
            !wrong.empty())
            return wrong;
    }
    return {};
}

std::string check_program(const std::string& source)
{
    // One question in eight whether to yield is then answered with yes, always
    // the same ones, so that loops are left and entered again.
    ::setenv("SLANG_SCHED_SEED", "7", 0);
    const auto plain = run({compiler_for(source), "run", "-O0", "-"}, source);
    if (!plain.failure.empty())
        return plain.failure;
    // An executable, because `slangc run` also checks for overflow with `-O3`.
    const auto optimized = build_and_run({"-O3"}, source);
    if (!optimized.failure.empty())
        return optimized.failure;
    if (std::string wrong =
            compare("-O3", optimized.result.out, plain.result.out);
        !wrong.empty())
        return wrong;
    if (!is_sixteenth(source))
        return {};
    const auto checked = build_and_run({"--asan", "-O1"}, source);
    if (!checked.failure.empty())
        return checked.failure;
    return compare("--asan", checked.result.out, plain.result.out);
}

std::string check_rejected(const Mistake& mistake)
{
    std::ostringstream out;
    std::ostringstream err;
    if (compile(driver::Command::Check, mistake.right, out, err) != 0)
        return "rejected without the mistake too:\n" + err.str();
    err.str({});
    if (compile(driver::Command::Check, mistake.wrong, out, err) == 0)
        return std::format("accepted, instead of {} on line {}", mistake.code,
                           mistake.line);
    bool is_found = false;
    std::istringstream errors(err.str());
    for (std::string line; std::getline(errors, line);) {
        const std::size_t at = line.find(": error[");
        if (at == std::string::npos)
            continue;
        if (!line.contains(std::format(":{}:", mistake.line)))
            return std::format("an error on another line than {}:\n{}",
                               mistake.line, err.str());
        is_found |= line.substr(at).starts_with(
            std::format(": error[{}]", mistake.code));
    }
    return is_found ? std::string{}
                    : std::format("no {} on line {}:\n{}", mistake.code,
                                  mistake.line, err.str());
}

/// @brief Names the stage that rejected a program.
/// @param errors What the compiler printed.
/// @return Name for a tally.
static std::string_view stage_of(std::string_view errors)
{
    constexpr std::array<std::pair<char, std::string_view>, 4> kStages{
        {{'L', "rejected by the lexer"},
         {'P', "rejected by the parser"},
         {'M', "rejected for its imports"},
         {'S', "rejected by sema"}}};
    const std::size_t at = errors.find("error[");
    if (at == std::string_view::npos)
        return "accepted";
    const char letter = errors.substr(at + 6, 1).front();
    const auto found = std::ranges::find(
        kStages, letter, &std::pair<char, std::string_view>::first);
    return found != kStages.end() ? found->second : "rejected elsewhere";
}

std::string check_text(const std::string& text, Tally* stages)
{
    std::ostringstream out;
    std::ostringstream err;
    const int status = compile(driver::Command::Build, text, out, err, driver::Emit::Ir);
    const std::string errors = err.str();
    if (stages != nullptr)
        ++(*stages)[stage_of(errors)];
    // Codes are for mistakes in the program. Any error after sema, also one from
    // the verifier of the HIR, is a mistake of the compiler.
    for (const std::string_view stage : {"error[codegen]: ", "error[opt]: "}) {
        if (errors.starts_with(stage) || errors.contains("\n" + std::string(stage)))
            return errors;
    }
    if (status != 0 && !errors.contains("error"))
        return std::format("status {} without an error", status);
    if (status == 0 && out.str().empty())
        return "accepted, but no IR";
    return {};
}

std::string change_tokens(std::string_view text, std::string_view other,
                          Choices& choices)
{
    const auto from = split_tokens(text);
    std::vector<std::string_view> tokens = from;
    const auto others = split_tokens(other);
    const auto at = [&](std::size_t size) {
        return static_cast<std::ptrdiff_t>(
            choices.below(static_cast<std::uint32_t>(size)));
    };
    // A few changes at once can pass checks that each alone would not.
    for (std::uint32_t i = 1 + choices.below(4); i > 0; --i) {
        if (tokens.empty())
            tokens.push_back(kTokens[0]);
        const auto first = tokens.begin() + at(tokens.size());
        const auto length =
            std::min<std::ptrdiff_t>(1 + choices.below(6), tokens.end() - first);
        switch (choices.below(14)) {
        case 0: tokens.erase(first, first + length); break;
        case 1: {
            const std::vector copy(first, first + length);
            tokens.insert(first, copy.begin(), copy.end());
            break;
        }
        case 2: std::swap(*first, tokens[static_cast<std::size_t>(at(tokens.size()))]); break;
        case 3: *first = kTokens[choices.below(kTokens.size())]; break;
        case 4: tokens.insert(first, kTokens[choices.below(kTokens.size())]); break;
        case 5:
            if (!from.empty())
                *first = from[static_cast<std::size_t>(at(from.size()))];
            break;
        case 6:
            if (!others.empty()) {
                const auto start = others.begin() + at(others.size());
                const auto count = std::min<std::ptrdiff_t>(
                    1 + choices.below(40), others.end() - start);
                tokens.insert(first, start, start + count);
            }
            break;
        default: {
            // A name for a name mostly gets past the parser.
            const auto& source = choices.below(4) == 0 ? others : from;
            std::vector<std::string_view> alike;
            std::ranges::copy_if(source, std::back_inserter(alike), [&](auto t) {
                return token_class(t) == token_class(*first);
            });
            if (!alike.empty())
                *first = alike[static_cast<std::size_t>(at(alike.size()))];
            break;
        }
        }
    }
    std::string changed;
    for (const std::string_view token : tokens)
        changed += token;
    return changed;
}

} // namespace slang::fuzz
