/// @file
/// @brief Parsing of the `slangc` command line and its usage text.

#include "slang/driver/driver.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <span>
#include <utility>

#include "slang/support/format.hpp"

namespace slang::driver {

namespace {

/// @brief A word that selects what `slangc` does.
struct CommandName {
    std::string_view name; ///< Word after `slangc`, or after `slangc dump`.
    Command command;       ///< What it selects.
};

/// @brief Commands that stand on their own.
constexpr std::array kCommands{
    CommandName{"run", Command::Run},     CommandName{"build", Command::Build},
    CommandName{"check", Command::Check}, CommandName{"test", Command::Test},
    CommandName{"explain", Command::Explain}, CommandName{"repl", Command::Repl},
    CommandName{"help", Command::Help},   CommandName{"-h", Command::Help},
    CommandName{"--help", Command::Help},
};

/// @brief What `slangc dump` can print.
constexpr std::array kDumps{
    CommandName{"tokens", Command::DumpTokens},
    CommandName{"ast", Command::DumpAst},
    CommandName{"hir", Command::DumpHir},
    CommandName{"ir", Command::DumpIr},
};

/// @brief Flags that commands have replaced, with the command to use instead.
constexpr std::array kReplacedFlags{
    std::pair<std::string_view, std::string_view>{"--run", "run"},
    std::pair<std::string_view, std::string_view>{"--repl", "repl"},
    std::pair<std::string_view, std::string_view>{"--dump-tokens",
                                                  "dump tokens"},
    std::pair<std::string_view, std::string_view>{"--dump-ast", "dump ast"},
    std::pair<std::string_view, std::string_view>{"--emit-hir", "dump hir"},
    std::pair<std::string_view, std::string_view>{"--emit-ir", "dump ir"},
    std::pair<std::string_view, std::string_view>{"--no-tokens", "check"},
};

/// @brief Looks up a command word.
/// @param table Words to search.
/// @param word Word from the command line.
/// @return The command, or `std::nullopt` for an unknown word.
std::optional<Command> find_command(std::span<const CommandName> table,
                                    std::string_view word)
{
    const auto it = std::ranges::find(table, word, &CommandName::name);
    if (it == table.end())
        return std::nullopt;
    return it->command;
}

/// @brief Names the command that took over from a removed flag.
/// @param arg Argument from the command line.
/// @return The error to show, or `std::nullopt` when @p arg never was a flag.
std::optional<std::string> replaced_flag_error(std::string_view arg)
{
    const auto it = std::ranges::find(
        kReplacedFlags, arg, &std::pair<std::string_view, std::string_view>::first);
    if (it == kReplacedFlags.end())
        return std::nullopt;
    return support::format("'{}' is now 'slangc {}'", arg, it->second);
}

/// @brief Extracts the value for a CLI option supporting both `--flag=val` and `--flag val`.
/// @param argc Total argument count.
/// @param argv Argument vector.
/// @param idx Current argument index (incremented if consuming the next argv slot).
/// @param arg Current argument view.
/// @param prefix Canonical option prefix (e.g., `"--log-level"`).
/// @return Option value string on success, or an error message if missing.
std::expected<std::string, std::string>
consume_flag_value(int argc, const char* const* argv, int& idx,
                   std::string_view arg, std::string_view prefix)
{
    if (arg.size() > prefix.size() && arg[prefix.size()] == '=')
        return std::string(arg.substr(prefix.size() + 1));
    if (idx + 1 < argc)
        return std::string(argv[++idx]);
    return std::unexpected(support::format("missing value for '{}'", prefix));
}

/// @brief Turns on the telemetry named by `--profile=<list>`.
/// @param list Comma-separated categories.
/// @param opts Options to change.
/// @return Nothing, or an error that names the unknown category.
std::expected<void, std::string> parse_profile(std::string_view list,
                                               DriverOptions& opts)
{
    std::size_t pos = 0;
    while (pos < list.size()) {
        const std::size_t comma = std::min(list.find(',', pos), list.size());
        const std::string_view item = list.substr(pos, comma - pos);
        const bool all = item == "all";
        if (!all && item != "alloc" && item != "region" && item != "coro") {
            return std::unexpected(
                support::format("unknown --profile category '{}'", item));
        }
        opts.profile_alloc |= all || item == "alloc";
        opts.profile_region |= all || item == "region";
        opts.profile_coro |= all || item == "coro";
        pos = comma + 1;
    }
    return {};
}

/// @brief Reads one option and its value.
/// @param argc Argument count.
/// @param argv Argument vector.
/// @param i Index of the option, moved to its value when that is separate.
/// @param opts Options to change.
/// @return Nothing, or what is wrong with the option.
std::expected<void, std::string> parse_option(int argc, const char* const* argv,
                                              int& i, DriverOptions& opts)
{
    const std::string_view arg = argv[i];
    const auto is = [arg](std::string_view name) {
        return arg == name ||
               (arg.starts_with(name) && arg[name.size()] == '=');
    };
    if (arg == "-h" || arg == "--help") {
        opts.command = Command::Help;
    } else if (arg == "--emit-comments") {
        if (opts.command != Command::DumpTokens)
            return std::unexpected("'--emit-comments' is for 'slangc dump tokens'");
        opts.emit_comments = true;
    } else if (arg == "--emit-obj" || is("-o")) {
        if (opts.command != Command::Build)
            return std::unexpected(
                support::format("'{}' is for 'slangc build'", arg));
        if (arg == "--emit-obj") {
            opts.emit_obj = true;
            return {};
        }
        auto val = consume_flag_value(argc, argv, i, arg, "-o");
        if (!val)
            return std::unexpected(val.error());
        opts.output_path = *val;
    } else if (is("--filter") || is("--timeout")) {
        const bool is_filter = is("--filter");
        const std::string_view name = is_filter ? "--filter" : "--timeout";
        if (opts.command != Command::Test)
            return std::unexpected(
                support::format("'{}' is for 'slangc test'", name));
        auto val = consume_flag_value(argc, argv, i, arg, name);
        if (!val)
            return std::unexpected(val.error());
        if (is_filter) {
            opts.test_filter = *std::move(val);
            return {};
        }
        std::uint32_t seconds = 0;
        const char* const last = val->data() + val->size();
        const auto [end, error] = std::from_chars(val->data(), last, seconds);
        if (error != std::errc{} || end != last)
            return std::unexpected("'--timeout' takes a whole number of seconds");
        opts.test_timeout = std::chrono::seconds(seconds);
    } else if (arg == "--fail-fast") {
        if (opts.command != Command::Test)
            return std::unexpected("'--fail-fast' is for 'slangc test'");
        opts.fail_fast = true;
    } else if (arg == "--asan" || arg == "--race") {
        if (opts.command != Command::Build && opts.command != Command::Test)
            return std::unexpected(support::format(
                "'{}' is for 'slangc build' and 'slangc test', which make an "
                "executable of its own", arg));
        const auto wanted = arg == "--asan" ? codegen::Sanitizer::Address
                                            : codegen::Sanitizer::Thread;
        if (opts.sanitizer != codegen::Sanitizer::None &&
            opts.sanitizer != wanted)
            return std::unexpected("'--asan' and '--race' exclude each other");
        opts.sanitizer = wanted;
        // Reports name lines.
        opts.emit_debug_info = true;
    } else if (is("--std-path")) {
        auto val = consume_flag_value(argc, argv, i, arg, "--std-path");
        if (!val)
            return std::unexpected(val.error());
        opts.std_path = *val;
    } else if (is("--error-format")) {
        auto val = consume_flag_value(argc, argv, i, arg, "--error-format");
        if (!val)
            return std::unexpected(val.error());
        if (*val != "short" && *val != "full")
            return std::unexpected("--error-format is 'full' or 'short'");
        opts.error_format = *val == "short" ? diag::ErrorFormat::Short
                                            : diag::ErrorFormat::Full;
    } else if (arg == "--deny-warnings") {
        opts.deny_warnings = true;
    } else if (arg == "-O0") {
        opts.opt_level = codegen::OptLevel::O0;
    } else if (arg == "-O1") {
        opts.opt_level = codegen::OptLevel::O1;
    } else if (arg == "-O2") {
        opts.opt_level = codegen::OptLevel::O2;
    } else if (arg == "-O3") {
        opts.opt_level = codegen::OptLevel::O3;
    } else if (arg == "-g") {
        opts.emit_debug_info = true;
    } else if (arg == "--overflow-checks") {
        opts.overflow_checks = true;
    } else if (arg == "--frame-pointers") {
        opts.frame_pointers = true;
    } else if (arg == "--instrument-functions") {
        opts.instrument_functions = true;
    } else if (arg == "--profile") {
        return parse_profile("all", opts);
    } else if (arg.starts_with("--profile=")) {
        return parse_profile(arg.substr(10), opts);
    } else if (is("--log-level")) {
        auto val = consume_flag_value(argc, argv, i, arg, "--log-level");
        if (!val)
            return std::unexpected(val.error());
        auto lvl = support::parse_log_level(*val);
        if (!lvl)
            return std::unexpected(lvl.error());
        opts.log_level = *lvl;
    } else if (is("--log-filter")) {
        auto val = consume_flag_value(argc, argv, i, arg, "--log-filter");
        if (!val)
            return std::unexpected(val.error());
        auto cat = support::parse_log_filter(*val);
        if (!cat)
            return std::unexpected(cat.error());
        opts.log_categories = *cat;
    } else if (auto replaced = replaced_flag_error(arg)) {
        return std::unexpected(*std::move(replaced));
    } else {
        return std::unexpected(support::format("unknown option '{}'", arg));
    }
    return {};
}

/// @brief Checks that the command got the files it needs.
/// @param opts Parsed options.
/// @return Nothing, or what is missing or too much.
std::expected<void, std::string> check_files(const DriverOptions& opts)
{
    const std::size_t count = opts.input_files.size();
    if (opts.command == Command::Run || opts.command == Command::Build ||
        opts.command == Command::Check) {
        for (const std::string& file : opts.input_files) {
            if (file.ends_with("_test.sl"))
                return std::unexpected(support::format(
                    "'{0}' holds tests; 'slangc test {0}' runs them", file));
        }
    }
    switch (opts.command) {
    case Command::Help:
        return {};
    case Command::Repl:
        if (count != 0)
            return std::unexpected("'slangc repl' takes no files");
        return {};
    case Command::Explain:
        if (count == 0)
            return std::unexpected("'slangc explain' needs a code, such as 'S0041'");
        return {};
    case Command::Check:
        if (count == 0)
            return std::unexpected("no input file");
        return {};
    case Command::Test:
        // Without a path, the driver takes the project's root.
        return {};
    case Command::Build:
        // Without a file, the driver looks for the project's.
        if (count > 1)
            return std::unexpected("'slangc build' takes one file, the one with 'main'");
        return {};
    case Command::Run:
        if (count > 1) {
            return std::unexpected(support::format(
                "'slangc run' takes one file; write '-- {}' to pass an "
                "argument to the program",
                opts.input_files[1]));
        }
        break;
    case Command::DumpTokens:
    case Command::DumpAst:
    case Command::DumpHir:
    case Command::DumpIr:
        if (count > 1)
            return std::unexpected("'slangc dump' takes one file");
        break;
    }
    if (count == 0)
        return std::unexpected("no input file");
    return {};
}

} // namespace

std::expected<DriverOptions, std::string>
parse_cli_args(int argc, const char* const* argv)
{
    DriverOptions opts;
    if (argc < 2)
        return opts;

    const std::string_view word = argv[1];
    int i = 2;
    if (word == "dump") {
        const auto what = argc > 2 ? find_command(kDumps, argv[2]) : std::nullopt;
        if (!what)
            return std::unexpected(
                "'slangc dump' needs 'tokens', 'ast', 'hir', or 'ir'");
        opts.command = *what;
        i = 3;
    } else if (const auto command = find_command(kCommands, word)) {
        opts.command = *command;
    } else if (auto replaced = replaced_flag_error(word)) {
        return std::unexpected(*std::move(replaced));
    } else if (word.ends_with(".sl")) {
        return std::unexpected(support::format(
            "no command given; 'slangc run {}' runs the program", word));
    } else {
        return std::unexpected(support::format("unknown command '{}'", word));
    }

    for (; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--") {
            if (opts.command != Command::Run)
                return std::unexpected(
                    "only 'slangc run' passes arguments to a program");
            opts.run_args.assign(argv + i + 1, argv + argc);
            break;
        }
        if (arg == "-" || !arg.starts_with('-')) {
            opts.input_files.emplace_back(arg);
            continue;
        }
        if (auto res = parse_option(argc, argv, i, opts); !res)
            return std::unexpected(res.error());
        if (opts.command == Command::Help)
            return opts;
    }
    if (auto res = check_files(opts); !res)
        return std::unexpected(res.error());
    return opts;
}

void print_usage(std::ostream& out, std::string_view program_name)
{
    out << "Usage: " << program_name << R"( <command> [options] [file]

Commands:
  run <file> [-- args]      Run a program; exits with the status of its main()
  build [file] [-o out]     Make an executable. Without a file, builds main.sl
                            in the entry directory that slang.toml names
  check <files>             Report errors without making anything
  test [paths]              Run the functions marked @[test] in the files
                            *_test.sl of these directories, or of the project
  explain <codes>           Show what an error such as S0041 means, with a wrong
                            and a right example
  repl                      Read, evaluate, and print, one line at a time
  dump tokens|ast|hir|ir <file>
                            Print what one stage of the compiler made
  help                      Show this text

A file named '-' is read from standard input.

Options:
  -O0 | -O1 | -O2 | -O3     How much to optimise (default -O0)
  -g                        Add debug information
  --overflow-checks         Stop when a result does not fit its integer type.
                            run, test, and -O0 always do; otherwise it wraps
  --error-format=full|short
                            'short' prints each error on one line, for tools
  --deny-warnings           Fail when there is a warning, as for an error
  --std-path=<dir>          Use the standard library in <dir>
  --frame-pointers          Keep frame pointers in all functions
  --profile[=alloc,region,coro]
                            Count allocations, regions, and coroutines
  --instrument-functions    Trace every call
  --log-level=<level>       trace, debug, info, warn, error, or off
  --log-filter=<parts>      Comma-separated: driver, source, lexer, parser,
                            sema, hir, module, bigint, codegen, runtime, all

Options of build:
  -o <path>                 Where to write (default a.out, or module.o)
  --emit-obj                Make an object file and its .slmod instead

Options of build and test:
  --asan                    Check every access for freed memory and bounds, to
                            find mistakes in @[unsafe] functions (slower)
  --race                    Report data races (much slower)

Options of test:
  --filter=<text>           Only tests with <text> in their full name
  --fail-fast               Stop at the first failure
  --timeout=<seconds>       Time for each test (default 10, 0 for no limit)

Options of dump tokens:
  --emit-comments           Print comments too
)";
}

} // namespace slang::driver
