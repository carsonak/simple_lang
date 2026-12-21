/// @file
/// @brief Parsing of the `slangc` command line and its help.
///
/// Commands and options are described once, in the tables below. Parsing, the
/// help of each command, the errors for an option given to the wrong command,
/// and the suggestions for a misspelt one all come from them.

#include "slang/driver/driver.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <optional>
#include <utility>
#include <vector>

#include "slang/support/format.hpp"
#include "slang/support/spelling.hpp"

namespace slang::driver {

namespace {

/// @brief A set of commands, one bit per `Command`.
using Commands = unsigned;

/// @brief The bit of one command.
/// @param c The command.
/// @return Its bit.
constexpr Commands bit(Command c) { return 1U << static_cast<unsigned>(c); }

/// Commands that compile a program, and take the options that shape it.
constexpr Commands kCompiling = bit(Command::Run) | bit(Command::Build) |
                                bit(Command::Check) | bit(Command::Test);
/// Commands that make code, and take the options of code generation.
constexpr Commands kGenerating =
    bit(Command::Run) | bit(Command::Build) | bit(Command::Test);
/// Every command.
constexpr Commands kAll = ~0U;

/// @brief A command: its word, what it takes, and what it does.
struct CommandInfo {
    std::string_view name;    ///< Word after `slangc`.
    Command command;          ///< What it selects.
    std::string_view args;    ///< What follows, for the usage line.
    std::string_view summary; ///< One line, for the list of commands.
    std::string_view details; ///< More, for its own help; may be empty.
};

/// @brief The commands, in the order of the help.
constexpr std::array kCommands{
    CommandInfo{"run", Command::Run, "<file> [-- <args>]",
                "Run a program; exits with the status of its main()",
                "Compiles the program in memory and runs it. Arguments after '--' "
                "go to the program."},
    CommandInfo{"build", Command::Build, "[<file>]",
                "Make an executable, or what --emit names",
                "Without a file, builds main.sl in the entry directory that "
                "slang.toml names. Text that --emit names goes to standard output "
                "unless -o names a file (-o - is standard output)."},
    CommandInfo{"check", Command::Check, "<files>",
                "Report errors and warnings without making anything", ""},
    CommandInfo{"test", Command::Test, "[<paths>]",
                "Run the functions marked @[test]",
                "Runs the tests in the files *_test.sl of these directories, or of "
                "the whole project, each in a process of its own."},
    CommandInfo{"explain", Command::Explain, "<codes>",
                "Show what a code such as S0041 means",
                "Prints the page of each code, with a wrong and a right example."},
    CommandInfo{"repl", Command::Repl, "",
                "Read, evaluate, and print, one line at a time", ""},
    CommandInfo{"cache", Command::Cache, "",
                "Show, empty, or trim the cache of compiled modules",
                "Builds, runs and tests keep each compiled module in a cache and "
                "use it again while its sources and options stay the same. The "
                "cache is --cache-dir, else $SLANG_CACHE_DIR, else 'dir' in the "
                "[cache] table of slang.toml, else $XDG_CACHE_HOME/slang, else "
                "~/.cache/slang. It keeps at most --cache-limit, "
                "$SLANG_CACHE_LIMIT, or 'limit' in slang.toml, by default 1G, and "
                "drops what was used longest ago. Without an option, shows where "
                "the cache is and how full."},
    CommandInfo{"help", Command::Help, "[<command>]",
                "Show this text, or the options of a command", ""},
};

/// @brief What an option means and which commands take it.
struct OptionInfo {
    std::string_view name;    ///< As written, such as `--emit`.
    std::string_view value;   ///< Its value for the help, or empty for none.
    Commands commands;        ///< Commands that take it.
    std::string_view help;    ///< What it does.
};

/// @brief The options, in the order of the help.
constexpr std::array kOptions{
    OptionInfo{"-o", "<path>", bit(Command::Build),
               "Where to write (default a.out, module.o, or standard output)"},
    OptionInfo{"--emit", "exe|obj|ir|hir|ast|tokens|layout", bit(Command::Build),
               "What to make (default exe); obj adds a .slmod with the exported "
               "signatures, layout gives the size of each type and stack frame"},
    OptionInfo{"--filter", "<text>", bit(Command::Test),
               "Only tests with <text> in their full name"},
    OptionInfo{"--fail-fast", "", bit(Command::Test), "Stop at the first failure"},
    OptionInfo{"--timeout", "<seconds>", bit(Command::Test),
               "Time for each test (default 10, 0 for no limit)"},
    OptionInfo{"--jobs", "<n>", bit(Command::Test),
               "Tests to run at once (default: number of cores)"},
    OptionInfo{"--asan", "", bit(Command::Build) | bit(Command::Test),
               "Check every access for freed memory and bounds, to find mistakes "
               "in @[unsafe] functions (slower)"},
    OptionInfo{"--race", "", bit(Command::Build) | bit(Command::Test),
               "Report data races (much slower)"},
    OptionInfo{"-O", "0|1|2|3", kGenerating,
               "How much to optimise (default -O0)"},
    OptionInfo{"-g", "", kGenerating, "Add debug information"},
    OptionInfo{"--target", "triple", kGenerating,
               "System to make code for, such as aarch64-linux-gnu (default: this "
               "one); only build --emit=obj and text links nothing"},
    OptionInfo{"--target-cpu", "name|native", kGenerating,
               "Processor to make code for (default x86-64 on x86-64; native "
               "for this machine's, which may not run elsewhere)"},
    OptionInfo{"--trace", "none|names|lines", kGenerating,
               "What a trap prints of the calls that led to it (default lines "
               "for run, test, and -O0, names otherwise)"},
    OptionInfo{"--overflow-checks", "", kGenerating,
               "Stop when a result does not fit its integer type; run, test, and "
               "-O0 always do"},
    OptionInfo{"--frame-pointers", "", kGenerating,
               "Keep frame pointers in all functions"},
    OptionInfo{"--profile", "name", kGenerating,
               "Options from a profile: dev (the default), release, or one in "
               "slang.toml"},
    OptionInfo{"--count", "[alloc,region,coro]", kGenerating,
               "Count allocations, regions, and coroutines"},
    OptionInfo{"--instrument-functions", "", kGenerating, "Trace every call"},
    OptionInfo{"--error-format", "full|short", kCompiling,
               "'short' prints each error on one line, for tools"},
    OptionInfo{"--deny-warnings", "", kCompiling,
               "Fail when there is a warning, as for an error"},
    OptionInfo{"--allow-unused", "", bit(Command::Build),
               "Build although a name is never used"},
    OptionInfo{"--check-deps", "", kCompiling,
               "Also type- and borrow-check imported std/package bodies"},
    OptionInfo{"--std-path", "<dir>", kCompiling | bit(Command::Repl),
               "Use the standard library in <dir>"},
    OptionInfo{"--clean", "", bit(Command::Cache), "Empty the cache"},
    OptionInfo{"--trim", "", bit(Command::Cache),
               "Drop what was used longest ago until the cache fits its limit"},
    OptionInfo{"--cache-dir", "<dir>", kGenerating | bit(Command::Cache),
               "Keep compiled modules in <dir>"},
    OptionInfo{"--cache-limit", "<size>", kGenerating | bit(Command::Cache),
               "Size the cache keeps, such as 512M or 2G"},
    OptionInfo{"--log-level", "<level>", kAll,
               "trace, debug, info, warn, error, or off"},
    OptionInfo{"--log-filter", "<parts>", kAll,
               "Comma-separated: driver, source, lexer, parser, sema, hir, module, "
               "bigint, codegen, runtime, all"},
    OptionInfo{"--help", "", kAll, "Show the help of the command (also -h)"},
};

/// @brief What `--emit` can name.
constexpr std::array kEmits{
    std::pair<std::string_view, Emit>{"exe", Emit::Exe},
    std::pair<std::string_view, Emit>{"obj", Emit::Obj},
    std::pair<std::string_view, Emit>{"ir", Emit::Ir},
    std::pair<std::string_view, Emit>{"hir", Emit::Hir},
    std::pair<std::string_view, Emit>{"ast", Emit::Ast},
    std::pair<std::string_view, Emit>{"tokens", Emit::Tokens},
    std::pair<std::string_view, Emit>{"layout", Emit::Layout},
};

/// @brief Spellings that were replaced, with the spelling to use instead.
constexpr std::array kReplaced{
    std::pair<std::string_view, std::string_view>{"--run", "slangc run"},
    std::pair<std::string_view, std::string_view>{"--repl", "slangc repl"},
    std::pair<std::string_view, std::string_view>{"--dump-tokens",
                                                  "slangc build --emit=tokens"},
    std::pair<std::string_view, std::string_view>{"--dump-ast",
                                                  "slangc build --emit=ast"},
    std::pair<std::string_view, std::string_view>{"--emit-hir",
                                                  "slangc build --emit=hir"},
    std::pair<std::string_view, std::string_view>{"--emit-ir",
                                                  "slangc build --emit=ir"},
    std::pair<std::string_view, std::string_view>{"--no-tokens", "slangc check"},
    std::pair<std::string_view, std::string_view>{"--emit-obj", "--emit=obj"},
    std::pair<std::string_view, std::string_view>{"-v", "--version"},
};

/// @brief Finds the description of a command.
/// @param c The command.
/// @return Its entry in `kCommands`.
const CommandInfo& info(Command c)
{
    return *std::ranges::find(kCommands, c, &CommandInfo::command);
}

/// @brief Names the commands of a set, for a message.
/// @param commands The set.
/// @return Such as `'slangc build' and 'slangc test'`.
std::string command_list(Commands commands)
{
    std::vector<std::string> names;
    for (const CommandInfo& c : kCommands)
        if ((commands & bit(c.command)) != 0 && c.command != Command::Help)
            names.push_back(support::format("'slangc {}'", c.name));
    std::string out;
    for (std::size_t i = 0; i < names.size(); ++i)
        out += (i == 0 ? "" : i + 1 == names.size() ? " and " : ", ") + names[i];
    return out;
}

/// @brief Names the spelling that replaced an old one.
/// @param arg Argument from the command line.
/// @return The error to show, or `std::nullopt` when @p arg never meant anything.
std::optional<std::string> replaced_error(std::string_view arg)
{
    const auto it = std::ranges::find(
        kReplaced, arg, &std::pair<std::string_view, std::string_view>::first);
    if (it == kReplaced.end())
        return std::nullopt;
    return support::format("'{}' is now '{}'", arg, it->second);
}

/// @brief Splits `--name=value` into its name.
/// @param arg Argument from the command line.
/// @return The part before `=`, `-O` for `-O2`, or all of it.
std::string_view option_name(std::string_view arg)
{
    if (arg.size() == 3 && arg.starts_with("-O"))
        return "-O";
    return arg.substr(0, arg.find('='));
}

/// @brief Takes the value of an option: `--name=value` or `--name value`.
/// @param argc Total argument count.
/// @param argv Argument vector.
/// @param idx Index of the option; moved to its value when that is separate.
/// @param arg The option as written.
/// @param name The option's name.
/// @return The value, or an error when it is missing.
std::expected<std::string, std::string>
take_value(int argc, const char* const* argv, int& idx, std::string_view arg,
           std::string_view name)
{
    if (arg.size() > name.size() && arg[name.size()] == '=')
        return std::string(arg.substr(name.size() + 1));
    if (idx + 1 < argc)
        return std::string(argv[++idx]);
    return std::unexpected(support::format("missing value for '{}'", name));
}

/// @brief Turns on the counters named by `--count=<list>`.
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
                support::format("unknown --count category '{}'", item));
        }
        opts.profile_alloc |= all || item == "alloc";
        opts.profile_region |= all || item == "region";
        opts.profile_coro |= all || item == "coro";
        pos = comma + 1;
    }
    return {};
}

/// @brief Reports an option that no command knows.
/// @param arg The option as written.
/// @param command The command it was given to.
/// @return The error, with the nearest option of that command if there is one.
std::string unknown_option(std::string_view arg, Command command)
{
    if (auto replaced = replaced_error(arg))
        return *std::move(replaced);
    if (arg == "--emit-comments")
        return "'--emit-comments' was removed: comments are not tokens";
    support::Closest near(option_name(arg));
    for (const OptionInfo& o : kOptions)
        if ((o.commands & bit(command)) != 0)
            near.offer(o.name);
    std::string message = support::format("unknown option '{}'", arg);
    if (!near.best().empty())
        message += "; " + near.hint();
    return message;
}

/// @brief Applies one option whose name is known.
/// @param name Name of the option.
/// @param argc Argument count.
/// @param argv Argument vector.
/// @param i Index of the option, moved to its value when that is separate.
/// @param opts Options to change.
/// @return Nothing, or what is wrong with its value.
std::expected<void, std::string> apply(std::string_view name, int argc,
                                       const char* const* argv, int& i,
                                       DriverOptions& opts)
{
    const std::string_view arg = argv[i];
    // What the command line sets wins over slang.toml and the profile.
    opts.given.insert(std::string(name));
    const auto value = [&] { return take_value(argc, argv, i, arg, name); };
    std::expected<std::string, std::string> val;
    // Options that take a value read it first.
    const auto it = std::ranges::find(kOptions, name, &OptionInfo::name);
    if (!it->value.empty() && name != "-O" && name != "--count") {
        val = value();
        if (!val)
            return std::unexpected(val.error());
    }
    if (name == "--help") {
        opts.help_topic = opts.command;
        opts.command = Command::Help;
    } else if (name == "-o") {
        opts.output_path = *val;
    } else if (name == "--emit") {
        const auto emit = std::ranges::find(
            kEmits, *val, &std::pair<std::string_view, Emit>::first);
        if (emit == kEmits.end())
            return std::unexpected(support::format(
                "'--emit' is exe, obj, ir, hir, ast, tokens, or layout, not '{}'", *val));
        opts.emit = emit->second;
    } else if (name == "--filter") {
        opts.test_filter = *std::move(val);
    } else if (name == "--timeout") {
        std::uint32_t seconds = 0;
        const char* const last = val->data() + val->size();
        const auto [end, error] = std::from_chars(val->data(), last, seconds);
        if (error != std::errc{} || end != last)
            return std::unexpected("'--timeout' takes a whole number of seconds");
        opts.test_timeout = std::chrono::seconds(seconds);
    } else if (name == "--jobs") {
        std::size_t jobs = 0;
        const char* const last = val->data() + val->size();
        const auto [end, error] = std::from_chars(val->data(), last, jobs);
        if (error != std::errc{} || end != last || jobs == 0)
            return std::unexpected("'--jobs' takes a positive whole number");
        opts.test_jobs = jobs;
    } else if (name == "--fail-fast") {
        opts.fail_fast = true;
    } else if (name == "--asan" || name == "--race") {
        const auto wanted = name == "--asan" ? codegen::Sanitizer::Address
                                             : codegen::Sanitizer::Thread;
        if (opts.sanitizer != codegen::Sanitizer::None && opts.sanitizer != wanted)
            return std::unexpected("'--asan' and '--race' exclude each other");
        opts.sanitizer = wanted;
        opts.emit_debug_info = true; // Reports name lines.
    } else if (name == "-O") {
        const char level = arg[2];
        if (level < '0' || level > '3')
            return std::unexpected(support::format(
                "'{}' is not a level; write -O0, -O1, -O2, or -O3", arg));
        opts.opt_level = static_cast<codegen::OptLevel>(level - '0');
    } else if (name == "-g") {
        opts.emit_debug_info = true;
    } else if (name == "--overflow-checks") {
        opts.overflow_checks = true;
    } else if (name == "--frame-pointers") {
        opts.frame_pointers = true;
    } else if (name == "--instrument-functions") {
        opts.instrument_functions = true;
    } else if (name == "--profile") {
        opts.profile = *std::move(val);
    } else if (name == "--count") {
        return parse_profile(arg == name ? "all" : arg.substr(name.size() + 1),
                             opts);
    } else if (name == "--target") {
        opts.target = *std::move(val);
    } else if (name == "--target-cpu") {
        if (val->empty())
            return std::unexpected("--target-cpu needs a name, such as native");
        opts.target_cpu = std::string(*val);
    } else if (name == "--trace") {
        if (*val == "none")
            opts.trace = TraceLevel::None;
        else if (*val == "names")
            opts.trace = TraceLevel::Names;
        else if (*val == "lines")
            opts.trace = TraceLevel::Lines;
        else
            return std::unexpected("--trace is 'none', 'names', or 'lines'");
    } else if (name == "--error-format") {
        if (*val != "short" && *val != "full")
            return std::unexpected("--error-format is 'full' or 'short'");
        opts.error_format =
            *val == "short" ? diag::ErrorFormat::Short : diag::ErrorFormat::Full;
    } else if (name == "--deny-warnings") {
        opts.deny_warnings = true;
    } else if (name == "--allow-unused") {
        opts.allow_unused = true;
    } else if (name == "--check-deps") {
        opts.check_deps = true;
    } else if (name == "--std-path") {
        opts.std_path = *val;
    } else if (name == "--clean") {
        opts.cache_clean = true;
    } else if (name == "--trim") {
        opts.cache_trim = true;
    } else if (name == "--cache-dir") {
        opts.cache_dir = *val;
    } else if (name == "--cache-limit") {
        opts.cache_limit = *val;
    } else if (name == "--log-level") {
        auto lvl = support::parse_log_level(*val);
        if (!lvl)
            return std::unexpected(lvl.error());
        opts.log_level = *lvl;
    } else if (name == "--log-filter") {
        auto cat = support::parse_log_filter(*val);
        if (!cat)
            return std::unexpected(cat.error());
        opts.log_categories = *cat;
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
    const std::string_view name = arg == "-h" ? "--help" : option_name(arg);
    const auto it = std::ranges::find(kOptions, name, &OptionInfo::name);
    // Only options with a value take `=value`; `-o` takes it apart.
    const bool fits = it != kOptions.end() &&
                      (arg.size() == name.size() || arg == "-h" || name == "-O" ||
                       (!it->value.empty() && name != "-o"));
    if (!fits)
        return std::unexpected(unknown_option(arg, opts.command));
    if ((it->commands & bit(opts.command)) == 0)
        return std::unexpected(support::format("'{}' is for {}", name,
                                               command_list(it->commands)));
    return apply(name, argc, argv, i, opts);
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
    case Command::Version:
    case Command::Test: // Without a path, the driver takes the project's root.
        return {};
    case Command::Repl:
        if (count != 0)
            return std::unexpected("'slangc repl' takes no files");
        return {};
    case Command::Batch:
        return {};
    case Command::Cache:
        if (count != 0)
            return std::unexpected("'slangc cache' takes no files");
        if (opts.cache_clean && opts.cache_trim)
            return std::unexpected("'--clean' and '--trim' exclude each other");
        return {};
    case Command::Explain:
        if (count == 0)
            return std::unexpected("'slangc explain' needs a code, such as 'S0041'");
        return {};
    case Command::Check:
        if (count == 0)
            return std::unexpected("'slangc check' needs a file");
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
        if (count == 0)
            return std::unexpected("'slangc run' needs a file");
        return {};
    }
    return {};
}

/// @brief Reads the word after `slangc`.
/// @param word The word.
/// @param next The argument after it, or empty.
/// @param opts Receives the command.
/// @return Nothing, or why the word is no command.
std::expected<void, std::string> parse_command(std::string_view word,
                                               std::string_view next,
                                               DriverOptions& opts)
{
    if (word == "-h" || word == "--help")
        return {};
    if (word == "--version") {
        opts.command = Command::Version;
        return {};
    }
    if (const auto it = std::ranges::find(kCommands, word, &CommandInfo::name);
        it != kCommands.end()) {
        opts.command = it->command;
        return {};
    }
    if (word == "dump") {
        const bool known = std::ranges::contains(
            kEmits, next, &std::pair<std::string_view, Emit>::first);
        return std::unexpected(support::format(
            "'slangc dump {0}' is now 'slangc build --emit={0}'",
            known ? next : "tokens"));
    }
    if (auto replaced = replaced_error(word))
        return std::unexpected(*std::move(replaced));
    if (word.ends_with(".sl"))
        return std::unexpected(support::format(
            "no command given; 'slangc run {}' runs the program", word));
    support::Closest near(word);
    for (const CommandInfo& c : kCommands)
        near.offer(c.name);
    std::string message = support::format("unknown command '{}'", word);
    if (!near.best().empty())
        message += "; " + near.hint();
    return std::unexpected(message);
}

/// @brief Writes one entry of a list: a head, and its text in a column that
///        is wrapped at 80 characters.
/// @param out Destination.
/// @param head What is described.
/// @param text Its description.
void print_entry(std::ostream& out, std::string_view head, std::string_view text)
{
    constexpr std::size_t kColumn = 28;
    constexpr std::size_t kWidth = 80;
    out << "  " << head;
    std::size_t at = 2 + head.size();
    if (at >= kColumn - 1) {
        out << '\n';
        at = 0;
    }
    bool first = true;
    while (!text.empty()) {
        const std::size_t room = kWidth - kColumn;
        std::size_t cut = text.size();
        if (cut > room) {
            cut = text.rfind(' ', room);
            if (cut == std::string_view::npos)
                cut = room;
        }
        out << std::string(first ? kColumn - at : kColumn, ' ')
            << text.substr(0, cut) << '\n';
        text.remove_prefix(std::min(text.size(), cut + 1));
        first = false;
    }
}

/// @brief Writes a paragraph wrapped at 80 characters.
/// @param out Destination.
/// @param text The paragraph.
void print_paragraph(std::ostream& out, std::string_view text)
{
    constexpr std::size_t kWidth = 80;
    while (!text.empty()) {
        std::size_t cut = text.size();
        if (cut > kWidth) {
            cut = text.rfind(' ', kWidth);
            if (cut == std::string_view::npos)
                cut = kWidth;
        }
        out << text.substr(0, cut) << '\n';
        text.remove_prefix(std::min(text.size(), cut + 1));
    }
}

/// @brief Writes the options that a command takes.
/// @param out Destination.
/// @param commands The command, or `kAll` for those that every command takes.
void print_options(std::ostream& out, Commands commands)
{
    for (const OptionInfo& o : kOptions) {
        if (commands == kAll ? o.commands != kAll : (o.commands & commands) == 0)
            continue;
        std::string head(o.name);
        if (o.name == "-O")
            head = "-O0 | -O1 | -O2 | -O3";
        else if (o.name == "--count")
            head += "[=alloc,region,coro]";
        else if (!o.value.empty())
            head += (o.name == "-o" ? " " : "=") + std::string(o.value);
        print_entry(out, head, o.help);
    }
}

} // namespace

std::expected<DriverOptions, std::string>
parse_cli_args(int argc, const char* const* argv)
{
    DriverOptions opts;
    if (argc < 2)
        return opts;

    const std::string_view word = argv[1];
    if (word == "--batch" && argc == 2) {
        opts.command = Command::Batch;
        return opts;
    }
    if (auto res = parse_command(word, argc > 2 ? argv[2] : "", opts); !res)
        return std::unexpected(res.error());
    if (opts.command == Command::Help && word == "help" && argc > 2) {
        // `slangc help build` is `slangc build --help`.
        DriverOptions topic;
        if (auto res = parse_command(argv[2], "", topic); !res)
            return std::unexpected(res.error());
        opts.help_topic = topic.command;
        return opts;
    }
    if (opts.command == Command::Help || opts.command == Command::Version)
        return opts;

    for (int i = 2; i < argc; ++i) {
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

void print_usage(std::ostream& out, std::optional<Command> topic)
{
    if (topic && *topic != Command::Version) {
        const CommandInfo& c = info(*topic);
        out << "Usage: slangc " << c.name << " [options] " << c.args << "\n\n"
            << c.summary << ".\n";
        if (!c.details.empty())
            print_paragraph(out, c.details);
        out << "\nOptions:\n";
        print_options(out, bit(*topic));
        if (topic == Command::Run || topic == Command::Check ||
            topic == Command::Build)
            out << "\nA file named '-' is read from standard input.\n";
        return;
    }
    out << "Usage: slangc <command> [options] [files]\n\nCommands:\n";
    for (const CommandInfo& c : kCommands)
        print_entry(out, support::format("{} {}", c.name, c.args), c.summary);
    out << "\nOptions of every command:\n";
    print_options(out, kAll);
    print_entry(out, "--version", "Show the version of slangc");
    out << "\n'slangc help <command>' shows the options of a command.\n";
}

std::string version_text()
{
    return support::format("slangc {}", SLANG_VERSION);
}

} // namespace slang::driver
