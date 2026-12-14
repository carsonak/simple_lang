/// @file
/// @brief CLI argument parsing and frontend driver orchestration.

#ifndef SLANG_DRIVER_DRIVER_HPP
#define SLANG_DRIVER_DRIVER_HPP

#include <expected>
#include <istream>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "slang/codegen/pass_pipeline.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/support/logger.hpp"

namespace slang {
/// @brief Command-line interface parsing and compiler session driver.
namespace driver {

/// @brief Parsed CLI options controlling the compiler frontend driver.
struct DriverOptions {
    std::vector<std::string> input_files;               ///< Positional `.sl` source file paths.
    support::LogLevel log_level = support::LogLevel::Off; ///< Active logging severity threshold.
    support::LogCategory log_categories = support::LogCategory::All; ///< Enabled logging subsystem filter.
    bool emit_comments = false; ///< Preserves comment tokens when `true`.
    bool dump_tokens = true;    ///< Prints formatted tokens to stdout when `true`.
    bool dump_ast = false;      ///< Parses input and dumps the arena AST when `true`.
    bool emit_hir = false;      ///< Runs semantic analysis and emits Typed HIR when `true`.
    bool emit_ir = false;       ///< Lowers HIR to LLVM 21 IR and prints it when `true`.
    bool emit_obj = false;      ///< Emits a native `.o` object file (and `.slmod` cache) when `true`.
    bool build_exe = false;     ///< Compiles and links a native AOT executable (`slangc build`) when `true`.
    bool run_jit = false;       ///< Compiles and executes `main()` via LLVM 21 ORC LLJIT when `true`.
    std::string output_path;    ///< Optional `-o <path>` destination for `.o` / `.slmod` / executable.
    std::string std_path;       ///< Optional `--std-path <dir>` override for `std.*` resolution.
    std::vector<std::string> run_args; ///< Program CLI arguments forwarded after `--`.
    codegen::OptLevel opt_level = codegen::OptLevel::O0; ///< LLVM optimization level (`-O0..-O3`).
    bool emit_debug_info = false;      ///< Emit DWARF v5 debug info (`-g`).
    bool frame_pointers = false;       ///< Preserve frame pointers (`--frame-pointers`).
    bool profile_alloc = false;        ///< Enable allocation telemetry (`--profile=alloc`).
    bool profile_region = false;       ///< Enable region telemetry (`--profile=region`).
    bool profile_coro = false;         ///< Enable coroutine telemetry (`--profile=coro`).
    bool instrument_functions = false; ///< Emit function entry/exit tracing (`--instrument-functions`).
    bool show_help = false;     ///< Prints usage information and exits with `0` when `true`.
    bool interactive = false;   ///< Runs line-by-line interactive prompt mode when `true`.
    bool run_repl = false;      ///< Runs the persistent LLJIT interactive REPL when `true`.
    bool dump_tokens_explicit = false; ///< Tracks whether `--dump-tokens` was explicitly set.
};

/// @brief Parses CLI arguments into DriverOptions.
/// @param argc Argument count (including program name at index `0`).
/// @param argv Null-terminated argument string array.
/// @return Parsed DriverOptions on success, or an error message string.
[[nodiscard]] std::expected<DriverOptions, std::string>
parse_cli_args(int argc, const char* const* argv);

/// @brief Writes CLI usage help text to @p out.
/// @param out Destination output stream.
/// @param program_name Invoked binary name printed in the usage line.
void print_usage(std::ostream& out, std::string_view program_name);

/// @brief Coordinates source loading, lexing, caret diagnostics rendering, and logging.
class Driver {
public:
    /// @brief Constructs a driver configured with @p options.
    /// @param options Parsed CLI options controlling execution.
    explicit Driver(DriverOptions options = {});

    /// @brief Executes the configured driver mode (help, files, stdin, or interactive).
    /// @param in Input stream used when no positional files are supplied.
    /// @param out Output stream for token dumps, prompts, and help text.
    /// @param err Error stream for caret diagnostics and I/O errors.
    /// @param log_sink Optional stream receiving structured logs (defaults to @p err when `nullptr`).
    /// @return Process exit code (`0` on success, non-zero on error).
    [[nodiscard]] int run(std::istream& in, std::ostream& out,
                          std::ostream& err, std::ostream* log_sink = nullptr);

    /// @brief Lexes a single immutable SourceBuffer and renders tokens or diagnostics.
    /// @param buffer Named source buffer to process.
    /// @param out Output stream for token dumps.
    /// @param err Error stream for caret diagnostics.
    /// @param logger Active logger for phase and trace output.
    /// @return `0` if no error diagnostics occurred, `1` otherwise.
    [[nodiscard]] int run_buffer(const source::SourceBuffer& buffer,
                                 std::ostream& out, std::ostream& err,
                                 support::Logger& logger) const;

    /// @brief Runs an interactive line-oriented session supporting multiline block comments.
    /// @param in Interactive input stream.
    /// @param out Output stream for prompts (`> ` / `... `) and token dumps.
    /// @param err Error stream for caret diagnostics.
    /// @param logger Active logger for phase and trace output.
    /// @return `0` on clean exit, or non-zero if EOF hits an unclosed block comment.
    [[nodiscard]] int run_interactive(std::istream& in, std::ostream& out,
                                      std::ostream& err,
                                      support::Logger& logger) const;

private:
    DriverOptions options_;
};

} // namespace driver
} // namespace slang

#endif // SLANG_DRIVER_DRIVER_HPP
