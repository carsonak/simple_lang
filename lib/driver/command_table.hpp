/// @file
/// @brief The commands and options of `slangc`, described once.
///
/// Parsing, the help of each command, the errors for an option given to the wrong command, and the
/// suggestions for a misspelt one all come from these tables.
#ifndef SLANG_LIB_DRIVER_COMMAND_TABLE_HPP
#define SLANG_LIB_DRIVER_COMMAND_TABLE_HPP

#include "slang/driver/driver.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace slang::driver {

/// @brief A set of commands, one bit per `Command`.
using Commands = unsigned;

/// @brief The bit of one command.
/// @param c The command.
/// @return Its bit.
constexpr Commands bit(Command c) {
  return 1U << static_cast<unsigned>(c);
}

/// Commands that compile a program, and take the options that shape it.
inline constexpr Commands kCompiling =
    bit(Command::Run) | bit(Command::Build) | bit(Command::Check) | bit(Command::Test);
/// Commands that make code, and take the options of code generation.
inline constexpr Commands kGenerating =
    bit(Command::Run) | bit(Command::Build) | bit(Command::Test);
/// Every command.
inline constexpr Commands kAll = ~0U;

/// @brief A command: its word, what it takes, and what it does.
struct CommandInfo {
  std::string_view name;    ///< Word after `slangc`.
  Command command;          ///< What it selects.
  std::string_view args;    ///< What follows, for the usage line.
  std::string_view summary; ///< One line, for the list of commands.
  std::string_view details; ///< More, for its own help; may be empty.
};

/// @brief The commands, in the order of the help.
inline constexpr std::array kCommands{
    CommandInfo{"run", Command::Run, "[<file>|<folder>] [-- <args>]",
                "Run a program; exits with the status of its main()",
                "Compiles the program and runs it. A program is a file with a "
                "'fun main', together with the files of its folder that have none. "
                "For a folder, runs the only program there; without an argument, "
                "the one that 'entry' in slang.toml names. Arguments after '--' "
                "go to the program."},
    CommandInfo{
        "build", Command::Build, "[<file>|<folder>]", "Make an executable, or what --emit names",
        "Finds the program as 'slangc run' does. Text that --emit names goes to standard output "
        "unless -o names a file (-o - is standard output)."},
    CommandInfo{"check", Command::Check, "[<files>|<folders>]",
                "Report errors and warnings without making anything",
                "Checks every program of a folder, or the folder as a module when "
                "it has none. Without an argument, checks what 'entry' in "
                "slang.toml names."},
    CommandInfo{"test", Command::Test, "[<paths>]", "Run the functions marked @[test]",
                "Runs the tests in the files *_test.sl of these directories, or of "
                "the whole project, each in a process of its own."},
    CommandInfo{"explain", Command::Explain, "<codes>", "Show what a code such as S0041 means",
                "Prints the page of each code, with a wrong and a right example."},
    CommandInfo{"repl", Command::Repl, "", "Read, evaluate, and print, one line at a time", ""},
    CommandInfo{"cache", Command::Cache, "", "Show, empty, or trim the cache of compiled modules",
                "Builds, runs and tests keep each compiled module in a cache and "
                "use it again while its sources and options stay the same. The "
                "cache is --cache-dir, else $SLANG_CACHE_DIR, else 'dir' in the "
                "[cache] table of slang.toml, else $XDG_CACHE_HOME/slang, else "
                "~/.cache/slang. It keeps at most --cache-limit, "
                "$SLANG_CACHE_LIMIT, or 'limit' in slang.toml, by default 1G, and "
                "drops what was used longest ago. Without an option, shows where "
                "the cache is and how full."},
    CommandInfo{"help", Command::Help, "[<command>]", "Show this text, or the options of a command",
                ""},
};

/// @brief What an option means and which commands take it.
struct OptionInfo {
  std::string_view name;  ///< As written, such as `--emit`.
  std::string_view value; ///< Its value for the help, or empty for none.
  Commands commands;      ///< Commands that take it.
  std::string_view help;  ///< What it does.
};

/// @brief The options, in the order of the help.
inline constexpr std::array kOptions{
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
    OptionInfo{"-O", "0|1|2|3", kGenerating, "How much to optimise (default -O0)"},
    OptionInfo{"-g", "", kGenerating, "Add debug information"},
    OptionInfo{"--target", "triple", kCompiling,
               "System to make code for, such as aarch64-linux-gnu (default: this "
               "one); a program for another one needs its runtime and a linker"},
    OptionInfo{"--target-cpu", "name|native", kCompiling,
               "Processor to make code for (default x86-64 on x86-64; native "
               "for this machine's, which may not run elsewhere)"},
    OptionInfo{"--linker", "compiler", bit(Command::Build),
               "C++ compiler that links the program (default: the one that built "
               "slangc, or clang++ for another system)"},
    OptionInfo{"--trace", "none|names|lines", kGenerating,
               "What a trap prints of the calls that led to it (default lines "
               "for run, test, and -O0, names otherwise)"},
    OptionInfo{"--overflow-checks", "", kGenerating,
               "Stop when a result does not fit its integer type; run, test, and "
               "-O0 always do"},
    OptionInfo{"--frame-pointers", "", kGenerating, "Keep frame pointers in all functions"},
    OptionInfo{"--profile", "name", kGenerating,
               "Options from a profile: dev (the default), release, or one in "
               "slang.toml"},
    OptionInfo{"--count", "[alloc,region,coro]", kGenerating,
               "Count allocations, regions, and coroutines"},
    OptionInfo{"--instrument-functions", "", kGenerating, "Trace every call"},
    OptionInfo{"--error-format", "full|short", kCompiling,
               "'short' prints each error on one line, for tools"},
    OptionInfo{"--deny-warnings", "", kCompiling, "Fail when there is a warning, as for an error"},
    OptionInfo{"--alone", "", bit(Command::Run) | bit(Command::Build) | bit(Command::Check),
               "Leave out the other files of the folder"},
    OptionInfo{"--allow-unused", "", bit(Command::Build), "Build although a name is never used"},
    OptionInfo{"--check-deps", "", kCompiling,
               "Also type- and borrow-check imported std/package bodies"},
    OptionInfo{"--std-path", "<dir>", kCompiling | bit(Command::Repl),
               "Use the standard library in <dir>"},
    OptionInfo{"--clean", "", bit(Command::Cache), "Empty the cache"},
    OptionInfo{"--trim", "", bit(Command::Cache),
               "Drop what was used longest ago until the cache fits its limit"},
    OptionInfo{"--cache-dir", "<dir>", kCompiling | bit(Command::Cache),
               "Keep compiled modules in <dir>"},
    OptionInfo{"--cache-limit", "<size>", kGenerating | bit(Command::Cache),
               "Size the cache keeps, such as 512M or 2G"},
    OptionInfo{"--log-level", "<level>", kAll, "trace, debug, info, warn, error, or off"},
    OptionInfo{"--log-filter", "<parts>", kAll,
               "Comma-separated: driver, source, lexer, parser, sema, hir, module, "
               "bigint, codegen, runtime, all"},
    OptionInfo{"--help", "", kAll, "Show the help of the command (also -h)"},
};

/// @brief Finds the description of a command.
/// @param c The command.
/// @return Its entry in `kCommands`.
inline const CommandInfo& info(Command c) {
  return *std::ranges::find(kCommands, c, &CommandInfo::command);
}

} // namespace slang::driver

#endif // SLANG_LIB_DRIVER_COMMAND_TABLE_HPP
