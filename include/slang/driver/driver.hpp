/// @file
/// @brief CLI argument parsing and frontend driver orchestration.

#ifndef SLANG_DRIVER_DRIVER_HPP
#define SLANG_DRIVER_DRIVER_HPP

#include <chrono>
#include <cstdint>
#include <expected>
#include <istream>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "slang/codegen/pass_pipeline.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/support/logger.hpp"

namespace slang {
/// @brief Command-line interface parsing and compiler session driver.
namespace driver {

/// @brief What one run of `slangc` does.
enum class Command : std::uint8_t {
    Help,       ///< `help`, or no command: print the usage.
    Run,        ///< `run`: compile in memory and execute `main()`.
    Build,      ///< `build`: make an executable or an object file.
    Check,      ///< `check`: report errors only.
    Test,       ///< `test`: build and run the functions marked `@[test]`.
    Explain,    ///< `explain`: print what codes mean.
    Repl,       ///< `repl`: read, evaluate, print.
    DumpTokens, ///< `dump tokens`: print the tokens.
    DumpAst,    ///< `dump ast`: print the syntax tree.
    DumpHir,    ///< `dump hir`: print the typed HIR.
    DumpIr,     ///< `dump ir`: print the LLVM IR.
};

/// @brief Parsed command line.
struct DriverOptions {
    Command command = Command::Help;      ///< What to do.
    std::vector<std::string> input_files; ///< Source files, `-` for standard input; codes for `explain`.
    std::vector<std::string> run_args;    ///< Arguments after `--`, for the program.
    std::string output_path;              ///< Value of `-o`, or empty.
    std::string std_path;                 ///< Value of `--std-path`, or empty.
    bool fail_fast = false;               ///< `--fail-fast`: stop at the first failed test.
    std::string test_filter;              ///< `--filter`: part of the names of the tests to run.
    std::chrono::seconds test_timeout{10}; ///< `--timeout` of each test; 0 for none.
    codegen::Sanitizer sanitizer = codegen::Sanitizer::None; ///< `--asan` or `--race`.
    bool emit_obj = false;      ///< `build` stops at an object file and its `.slmod`.
    bool emit_comments = false; ///< `dump tokens` prints comments too.
    diag::ErrorFormat error_format = diag::ErrorFormat::Full; ///< `--error-format`.
    bool deny_warnings = false; ///< `--deny-warnings`: a warning fails like an error.
    codegen::OptLevel opt_level = codegen::OptLevel::O0; ///< `-O0` to `-O3`.
    bool emit_debug_info = false;      ///< Emit DWARF v5 debug info (`-g`).
    bool overflow_checks = false;      ///< `--overflow-checks`; see checks_overflow().
    bool frame_pointers = false;       ///< Preserve frame pointers (`--frame-pointers`).
    bool profile_alloc = false;        ///< Enable allocation telemetry (`--profile=alloc`).
    bool profile_region = false;       ///< Enable region telemetry (`--profile=region`).
    bool profile_coro = false;         ///< Enable coroutine telemetry (`--profile=coro`).
    bool instrument_functions = false; ///< Emit function entry/exit tracing (`--instrument-functions`).
    support::LogLevel log_level = support::LogLevel::Off; ///< Active logging severity threshold.
    support::LogCategory log_categories = support::LogCategory::All; ///< Enabled logging subsystem filter.
};

/// @brief Tells whether integer arithmetic stops the program when a result
///        does not fit, instead of wrapping.
/// @param options Command line.
/// @return `true` for `run`, `test`, `-O0`, and `--overflow-checks`.
[[nodiscard]] constexpr bool checks_overflow(const DriverOptions& options)
{
    return options.overflow_checks || options.command == Command::Run ||
           options.command == Command::Test ||
           options.opt_level == codegen::OptLevel::O0;
}

/// @brief Parses CLI arguments into DriverOptions.
/// @param argc Argument count (including program name at index `0`).
/// @param argv Argument strings.
/// @return The options, or what is wrong with the command line.
[[nodiscard]] std::expected<DriverOptions, std::string>
parse_cli_args(int argc, const char* const* argv);

/// @brief Writes CLI usage help text to @p out.
/// @param out Destination output stream.
/// @param program_name Invoked binary name printed in the usage line.
void print_usage(std::ostream& out, std::string_view program_name);

/// @brief Runs one command of `slangc`.
class Driver {
public:
    /// @brief Constructs a driver configured with @p options.
    /// @param options Parsed command line.
    explicit Driver(DriverOptions options = {});

    /// @brief Executes the command.
    /// @param in Standard input: the source when a file is named `-`, or the REPL's.
    /// @param out Receives what the command prints.
    /// @param err Receives errors and warnings.
    /// @param log_sink Receives log messages (defaults to @p err when `nullptr`).
    /// @return Status of the program for `run`; otherwise `0`, or `1` on an error.
    [[nodiscard]] int run(std::istream& in, std::ostream& out,
                          std::ostream& err, std::ostream* log_sink = nullptr);

private:
    DriverOptions options_;
};

} // namespace driver
} // namespace slang

#endif // SLANG_DRIVER_DRIVER_HPP
