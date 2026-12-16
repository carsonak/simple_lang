/// @file
/// @brief Persistent interactive REPL session backed by LLVM 21 ORC `LLJIT`.

#ifndef SLANG_DRIVER_REPL_HPP
#define SLANG_DRIVER_REPL_HPP

#include <cstddef>
#include <istream>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

namespace slang::support {
class Logger;
} // namespace slang::support

namespace slang::driver {

/// @brief Stateful interactive read-eval-print session accumulating imports,
///        type/function declarations, and variable bindings across evaluations.
class ReplSession {
public:
    /// @brief Constructs a new empty REPL session.
    /// @param logger Optional compiler logger for diagnostic tracing.
    explicit ReplSession(support::Logger* logger = nullptr);

    /// @brief Checks whether accumulated source @p src has balanced delimiters,
    ///        strings, and nested block comments.
    /// @param src Accumulated input buffer.
    /// @return `true` when ready to evaluate, `false` when more lines are needed.
    [[nodiscard]] static bool is_input_complete(std::string_view src) noexcept;

    /// @brief Evaluates a single complete REPL snippet or `:command`.
    /// @param input Complete input snippet or meta-command.
    /// @param out Output stream for expression values, types, and `:help` text.
    /// @param err Error stream for caret diagnostics and runtime errors.
    /// @return `0` on success, `1` on error, or `-1` when `:quit` / `exit` is requested.
    [[nodiscard]] int eval_line(std::string_view input, std::ostream& out,
                                std::ostream& err);

    /// @brief Runs the interactive prompt loop (`> ` / `... `) until EOF or quit.
    /// @param in Input stream.
    /// @param out Output stream.
    /// @param err Error stream.
    /// @return `0` on clean exit, `1` on EOF with unclosed input.
    [[nodiscard]] int run(std::istream& in, std::ostream& out,
                          std::ostream& err);

    /// @brief Clears all accumulated imports, declarations, and variable bindings.
    void reset();

private:
    std::vector<std::string> imports_;
    std::vector<std::string> decls_;
    std::vector<std::string> bindings_;
    std::size_t eval_counter_ = 1;
    support::Logger* logger_ = nullptr;

    [[nodiscard]] std::string build_preamble() const;
    [[nodiscard]] int handle_meta_command(std::string_view cmd,
                                          std::ostream& out,
                                          std::ostream& err);
};

} // namespace slang::driver

#endif // SLANG_DRIVER_REPL_HPP
