/// @file
/// @brief Implementation of slang::driver::ReplSession.

#include "slang/driver/repl.hpp"

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>

#include <array>
#include <cctype>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>

#include "module_loader.hpp"
#include "slang/ast/ast_printer.hpp"
#include "slang/codegen/ir_emitter.hpp"
#include "slang/codegen/jit_engine.hpp"
#include "slang/codegen/llvm_context.hpp"
#include "slang/codegen/pass_pipeline.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/hir/hir_printer.hpp"
#include "slang/parser/parser.hpp"
#include "slang/sema/sema.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/support/format.hpp"
#include "slang/support/logger.hpp"
#include "slang/diag/codes.hpp"
#include "slang/hir/module.hpp"

namespace slang::driver {

namespace {

/// @brief Trims leading and trailing ASCII whitespace from @p sv.
/// @param sv Input view.
/// @return Trimmed view.
std::string_view trim_ws(std::string_view sv) noexcept
{
    while (!sv.empty() &&
           std::isspace(static_cast<unsigned char>(sv.front())) != 0) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() &&
           std::isspace(static_cast<unsigned char>(sv.back())) != 0) {
        sv.remove_suffix(1);
    }
    return sv;
}

/// @brief Returns `true` if @p sv starts with keyword @p kw followed by whitespace or delimiter.
/// @param sv Trimmed input snippet.
/// @param kw Keyword prefix.
/// @return `true` if @p sv starts with @p kw as a whole token.
bool starts_with_kw(std::string_view sv, std::string_view kw) noexcept
{
    if (!sv.starts_with(kw))
        return false;
    if (sv.size() == kw.size())
        return true;
    const unsigned char next = static_cast<unsigned char>(sv[kw.size()]);
    return std::isalnum(next) == 0 && next != '_';
}

/// @brief Checks if a source snippet is a top-level declaration (`pub`, `struct`, `enum`, `interface`, `type`, `fun`).
/// @param sv Trimmed input snippet.
/// @return `true` for top-level declarations.
bool is_top_decl(std::string_view sv) noexcept
{
    return starts_with_kw(sv, "pub") || starts_with_kw(sv, "struct") ||
           starts_with_kw(sv, "enum") || starts_with_kw(sv, "interface") ||
           starts_with_kw(sv, "type") || starts_with_kw(sv, "fun");
}

/// @brief Checks if a source snippet should be executed as a statement rather than a bare expression.
/// @param sv Trimmed input snippet.
/// @return `true` if statement-like.
bool is_stmt_like(std::string_view sv) noexcept
{
    return starts_with_kw(sv, "var") || starts_with_kw(sv, "const") ||
           starts_with_kw(sv, "for") || starts_with_kw(sv, "region") ||
           starts_with_kw(sv, "return") || (!sv.empty() && sv.back() == ';');
}

/// @brief Checks if @p sv is a persistent binding/assignment suitable for re-evaluating in subsequent lines.
/// @param sv Trimmed statement snippet.
/// @return `true` if `var`/`const` or assignment without `print` side effects.
bool is_persistent_binding(std::string_view sv) noexcept
{
    if (sv.find("print(") != std::string_view::npos ||
        sv.find("println(") != std::string_view::npos ||
        sv.find("eprint(") != std::string_view::npos ||
        sv.find("eprintln(") != std::string_view::npos) {
        return false;
    }
    if (starts_with_kw(sv, "var") || starts_with_kw(sv, "const"))
        return true;
    // Also persist simple/compound assignments (`x = 5;`, `x += 1;`, `p.x = 2;`)
    if (!starts_with_kw(sv, "for") && !starts_with_kw(sv, "region") &&
        !starts_with_kw(sv, "return") && !starts_with_kw(sv, "if") &&
        !starts_with_kw(sv, "match")) {
        for (std::size_t i = 0; i < sv.size(); ++i) {
            if (sv[i] == '=') {
                const char prev = i > 0 ? sv[i - 1] : '\0';
                const char next = i + 1 < sv.size() ? sv[i + 1] : '\0';
                if (prev != '!' && prev != '<' && prev != '>' && prev != '=' &&
                    next != '=' && next != '>') {
                    return true;
                }
            }
        }
    }
    return false;
}

/// @brief What to do with the errors of a snippet.
enum class Errors : std::uint8_t {
    Show,       ///< Write them all.
    Hide,       ///< Write none: the snippet is compiled only to look at it.
    ShowUnused, ///< Accept values that nothing uses, and write the others.
};

/// @brief Compiles @p src, with the modules that it imports.
/// @param name Virtual buffer name.
/// @param src Full source text.
/// @param err Error stream.
/// @param logger Optional logger.
/// @param errors What to do with errors.
/// @return Lowered HirModule on success, or `std::nullopt` on error.
std::optional<hir::HirModule>
compile_to_hir(std::string_view name, std::string_view src, std::ostream& err,
               support::Logger* logger, Errors errors = Errors::Show)
{
    const source::SourceBuffer buf{std::string(name), std::string(src)};
    diag::DiagnosticEngine diags;
    LoadedModules modules;
    const auto failed = [&] {
        bool any = false;
        for (const auto& d : diags.diagnostics()) {
            // Each line is wrapped in code of the REPL's own, whose variables
            // would always look unused.
            if ((errors == Errors::ShowUnused && d.code == diag::Code::S0037) ||
                d.severity == diag::DiagnosticSeverity::Warning)
                continue;
            any = any || d.severity == diag::DiagnosticSeverity::Error;
            const std::uint32_t file = d.span.start.file;
            if (errors != Errors::Hide)
                diag::render_diagnostic(
                    d, file == 0 ? buf : *modules.buffers.at(file - 1), err, 1);
        }
        return any;
    };
    parser::Parser p(buf, diags, logger);
    const auto parsed = p.parse_program();
    if (!diags.has_errors())
        load_imported_modules(parsed.program, {}, {}, logger, diags, modules);
    if (diags.has_errors()) {
        (void)failed();
        return std::nullopt;
    }
    sema::SemanticAnalyzer sa(diags, logger);
    const std::array programs{&parsed.program};
    auto hir_mod = sa.analyze_with_imports("repl", programs, modules.imports);
    if (diags.has_errors() && failed())
        return std::nullopt;
    return hir_mod;
}

} // namespace

ReplSession::ReplSession(support::Logger* logger) : logger_(logger) {}

void ReplSession::reset()
{
    imports_.clear();
    decls_.clear();
    bindings_.clear();
    eval_counter_ = 1;
}

bool ReplSession::is_input_complete(std::string_view src) noexcept
{
    int brace_depth = 0;
    int paren_depth = 0;
    int bracket_depth = 0;
    int block_comment_depth = 0;
    bool in_line_comment = false;
    bool in_string = false;
    bool in_char = false;

    for (std::size_t i = 0; i < src.size(); ++i) {
        const char c = src[i];
        if (in_line_comment) {
            if (c == '\n')
                in_line_comment = false;
            continue;
        }
        if (block_comment_depth > 0) {
            if (c == '/' && i + 1 < src.size() && src[i + 1] == '*') {
                ++block_comment_depth;
                ++i;
            } else if (c == '*' && i + 1 < src.size() && src[i + 1] == '/') {
                --block_comment_depth;
                ++i;
            }
            continue;
        }
        if (in_string) {
            if (c == '\\') {
                ++i;
                continue;
            }
            if (c == '"')
                in_string = false;
            continue;
        }
        if (in_char) {
            if (c == '\\') {
                ++i;
                continue;
            }
            if (c == '\'')
                in_char = false;
            continue;
        }

        if (c == '/' && i + 1 < src.size()) {
            if (src[i + 1] == '/') {
                in_line_comment = true;
                ++i;
                continue;
            }
            if (src[i + 1] == '*') {
                ++block_comment_depth;
                ++i;
                continue;
            }
        }
        if (c == '"') {
            in_string = true;
            continue;
        }
        if (c == '\'') {
            in_char = true;
            continue;
        }
        if (c == '{')
            ++brace_depth;
        else if (c == '}')
            --brace_depth;
        else if (c == '(')
            ++paren_depth;
        else if (c == ')')
            --paren_depth;
        else if (c == '[')
            ++bracket_depth;
        else if (c == ']')
            --bracket_depth;
    }

    return block_comment_depth == 0 && !in_string && !in_char &&
           brace_depth <= 0 && paren_depth <= 0 && bracket_depth <= 0;
}

std::string ReplSession::build_preamble() const
{
    std::string out;
    for (const auto& imp : imports_) {
        out += imp;
        out.push_back('\n');
    }
    for (const auto& d : decls_) {
        out += d;
        out.push_back('\n');
    }
    return out;
}

int ReplSession::handle_meta_command(std::string_view cmd, std::ostream& out,
                                     std::ostream& err)
{
    const std::string_view trimmed = trim_ws(cmd);
    if (trimmed == ":quit" || trimmed == ":q")
        return -1;
    if (trimmed == ":help" || trimmed == ":h") {
        out << "REPL commands:\n"
            << "  :help             Show this help\n"
            << "  :type <expr>      Print inferred type of <expr>\n"
            << "  :ast <code>       Print parsed AST\n"
            << "  :hir <code>       Print typed HIR\n"
            << "  :ir <code>        Print LLVM 21 IR\n"
            << "  :load <file.sl>   Load declarations from file\n"
            << "  :reset            Clear session declarations & bindings\n"
            << "  :quit | exit      Exit the REPL\n";
        return 0;
    }
    if (trimmed == ":reset") {
        reset();
        out << "session reset.\n";
        return 0;
    }
    if (trimmed.starts_with(":type ")) {
        const std::string_view expr = trim_ws(trimmed.substr(6));
        std::string src = build_preamble();
        src += "fun __repl_type() -> i64 {\n";
        for (const auto& b : bindings_) {
            src += b;
            src.push_back('\n');
        }
        src += support::format("const __repl_t = ({});\nreturn 0;\n}}\n", expr);
        auto hir_mod = compile_to_hir("<repl:type>", src, err, logger_);
        if (!hir_mod)
            return 1;
        for (const auto& fn : hir_mod->functions) {
            if (fn.name == "__repl_type") {
                for (const auto& loc : fn.locals) {
                    if (loc.name == "__repl_t") {
                        out << hir_mod->types.to_string(loc.type) << '\n';
                        return 0;
                    }
                }
            }
        }
        return 1;
    }
    if (trimmed.starts_with(":ast ") || trimmed.starts_with(":hir ") ||
        trimmed.starts_with(":ir ")) {
        const bool want_ast = trimmed.starts_with(":ast ");
        const bool want_hir = trimmed.starts_with(":hir ");
        const std::string_view code = trim_ws(trimmed.substr(want_ast ? 5 : (want_hir ? 5 : 4)));
        std::string src = build_preamble();
        if (is_top_decl(code)) {
            src += std::string(code);
        } else {
            src += "fun __repl_inspect() -> i64 {\n";
            for (const auto& b : bindings_) {
                src += b;
                src.push_back('\n');
            }
            src += std::string(code);
            if (!code.ends_with(';') && !code.ends_with('}'))
                src.push_back(';');
            src += "\nreturn 0;\n}\n";
        }

        if (want_ast) {
            const source::SourceBuffer buf("<repl:inspect>", src);
            diag::DiagnosticEngine diags;
            parser::Parser p(buf, diags, logger_);
            const auto parsed = p.parse_program();
            for (const auto& d : diags.diagnostics())
                diag::render_diagnostic(d, buf, err, 1);
            if (diags.has_errors())
                return 1;
            ast::print_ast(parsed.program, out);
            return 0;
        }
        // The value is looked at here, not used.
        const auto hir_mod = compile_to_hir("<repl:inspect>", src, err, logger_,
                                            Errors::ShowUnused);
        if (!hir_mod)
            return 1;
        if (want_hir) {
            hir::print_hir(*hir_mod, out);
            return 0;
        }
        codegen::LlvmBackendContext backend(logger_);
        auto llvm_mod = codegen::emit_llvm_ir(backend, *hir_mod, logger_);
        if (!llvm_mod) {
            err << "error[codegen]: " << llvm_mod.error() << '\n';
            return 1;
        }
        out << backend.emit_ir_string(**llvm_mod);
        return 0;
    }
    if (trimmed.starts_with(":load ")) {
        const std::string path(trim_ws(trimmed.substr(6)));
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            err << support::format("error: failed to open '{}'\n", path);
            return 1;
        }
        std::string content((std::istreambuf_iterator<char>(file)),
                            std::istreambuf_iterator<char>());
        std::string test_src = build_preamble() + content + "\n";
        if (!compile_to_hir(path, test_src, err, logger_))
            return 1;
        decls_.push_back(std::move(content));
        out << support::format("loaded '{}'\n", path);
        return 0;
    }

    err << support::format("unknown REPL command '{}' (try :help)\n", trimmed);
    return 1;
}

int ReplSession::eval_line(std::string_view input, std::ostream& out,
                           std::ostream& err)
{
    const std::string_view trimmed = trim_ws(input);
    if (trimmed.empty())
        return 0;
    if (trimmed == "exit")
        return -1;
    if (trimmed.front() == ':')
        return handle_meta_command(trimmed, out, err);

    const std::string unit_name = support::format("<repl:{}>", eval_counter_);

    // 1. `import ...;`
    if (starts_with_kw(trimmed, "import")) {
        std::string line(trimmed);
        if (!line.ends_with(';'))
            line.push_back(';');
        std::string src = build_preamble() + line +
                          "\nfun __repl_imp_check() -> i64 { return 0; }\n";
        if (!compile_to_hir(unit_name, src, err, logger_))
            return 1;
        imports_.push_back(std::move(line));
        ++eval_counter_;
        return 0;
    }

    // 2. Top-level declaration (`struct`, `enum`, `interface`, `type`, `fun`, `pub`)
    if (is_top_decl(trimmed)) {
        std::string src = build_preamble() + std::string(trimmed) +
                          "\nfun __repl_decl_check() -> i64 { return 0; }\n";
        if (!compile_to_hir(unit_name, src, err, logger_))
            return 1;
        decls_.emplace_back(trimmed);
        ++eval_counter_;
        return 0;
    }

    const std::string fn_name = "main";

    // 3. Statement-like input (`var`, `const`, `for`, `region`, `return`, or ending with `;`)
    if (is_stmt_like(trimmed)) {
        std::string stmt(trimmed);
        if (!stmt.ends_with(';') && !stmt.ends_with('}'))
            stmt.push_back(';');
        std::string src = build_preamble();
        src += support::format("fun {}() -> i64 {{\n", fn_name);
        for (const auto& b : bindings_) {
            src += b;
            src.push_back('\n');
        }
        src += stmt;
        src += "\nreturn 0;\n}\n";

        auto hir_mod = compile_to_hir(unit_name, src, err, logger_);
        if (!hir_mod)
            return 1;

        codegen::LlvmBackendContext backend(logger_);
        auto llvm_mod = codegen::emit_llvm_ir(backend, *hir_mod, logger_);
        if (!llvm_mod) {
            err << "error[codegen]: " << llvm_mod.error() << '\n';
            return 1;
        }
        if (auto opt_res = codegen::run_optimization_pipeline(
                **llvm_mod, codegen::OptLevel::O0, logger_);
            !opt_res) {
            err << "error[opt]: " << opt_res.error() << '\n';
            return 1;
        }
        auto jit = codegen::JitEngine::create(logger_);
        if (!jit) {
            err << "error[jit]: " << jit.error() << '\n';
            return 1;
        }
        if (auto add_res = (*jit)->add_module(std::move(*llvm_mod),
                                              backend.take_context());
            !add_res) {
            err << "error[jit]: " << add_res.error() << '\n';
            return 1;
        }
        auto res = (*jit)->run_i64(fn_name);
        if (!res) {
            err << "error[jit]: " << res.error() << '\n';
            return 1;
        }
        if (is_persistent_binding(stmt))
            bindings_.push_back(std::move(stmt));
        ++eval_counter_;
        return 0;
    }

    // 4. Bare expression: inspect type first; if non-void, format via `f"{__repl_res:r}"`.
    std::string probe_src = build_preamble();
    probe_src += support::format("fun {}() -> i64 {{\n", fn_name);
    for (const auto& b : bindings_) {
        probe_src += b;
        probe_src.push_back('\n');
    }
    probe_src += support::format("const __repl_res = ({});\nreturn 0;\n}}\n", trimmed);

    auto probe_hir = compile_to_hir(unit_name, probe_src, err, logger_,
                                    Errors::Hide);
    hir::TypeId res_ty = hir::kInvalidTypeId;
    std::string type_str;
    if (probe_hir) {
        for (const auto& fn : probe_hir->functions) {
            if (fn.name == fn_name) {
                for (const auto& loc : fn.locals) {
                    if (loc.name == "__repl_res") {
                        res_ty = loc.type;
                        type_str = probe_hir->types.to_string(res_ty);
                        break;
                    }
                }
            }
        }
    }

    const bool is_void =
        (res_ty == hir::kInvalidTypeId || res_ty == probe_hir->types.void_ty());
    std::string exec_src = build_preamble();
    if (is_void) {
        exec_src += support::format("fun {}() -> i64 {{\n", fn_name);
        for (const auto& b : bindings_) {
            exec_src += b;
            exec_src.push_back('\n');
        }
        exec_src += support::format("{};\nreturn 0;\n}}\n", trimmed);
    } else {
        exec_src += "fun __repl_show(out: *mut String) "
                    "{ out.push_str(__repl_text() as str); }\n"
                    "fun __repl_text() -> String {\n";
        for (const auto& b : bindings_) {
            exec_src += b;
            exec_src.push_back('\n');
        }
        exec_src += support::format(
            "const __repl_res = ({});\nreturn f\"{{__repl_res:r}}\";\n}}\n",
            trimmed);
    }

    auto hir_mod = compile_to_hir(unit_name, exec_src, err, logger_);
    if (!hir_mod)
        return 1;

    codegen::LlvmBackendContext backend(logger_);
    auto llvm_mod = codegen::emit_llvm_ir(backend, *hir_mod, logger_);
    if (!llvm_mod) {
        err << "error[codegen]: " << llvm_mod.error() << '\n';
        return 1;
    }
    if (auto opt_res = codegen::run_optimization_pipeline(
            **llvm_mod, codegen::OptLevel::O0, logger_);
        !opt_res) {
        err << "error[opt]: " << opt_res.error() << '\n';
        return 1;
    }
    auto jit = codegen::JitEngine::create(logger_);
    if (!jit) {
        err << "error[jit]: " << jit.error() << '\n';
        return 1;
    }
    if (auto add_res =
            (*jit)->add_module(std::move(*llvm_mod), backend.take_context());
        !add_res) {
        err << "error[jit]: " << add_res.error() << '\n';
        return 1;
    }

    if (is_void) {
        auto res = (*jit)->run_i64(fn_name);
        if (!res) {
            err << "error[jit]: " << res.error() << '\n';
            return 1;
        }
    } else {
        auto res = (*jit)->run_str("_.__repl_show");
        if (!res) {
            err << "error[jit]: " << res.error() << '\n';
            return 1;
        }
        out << *res << " : " << type_str << '\n';
    }

    ++eval_counter_;
    return 0;
}

int ReplSession::run(std::istream& in, std::ostream& out, std::ostream& err)
{
    std::string pending;
    while (true) {
        out << (pending.empty() ? "> " : "... ") << std::flush;
        std::string line;
        if (!std::getline(in, line)) {
            if (!pending.empty()) {
                const int rc = eval_line(pending, out, err);
                return rc < 0 ? 0 : rc;
            }
            break;
        }

        if (pending.empty() && trim_ws(line) == "exit")
            break;

        if (!pending.empty())
            pending.push_back('\n');
        pending += line;

        if (!is_input_complete(pending))
            continue;

        const int rc = eval_line(pending, out, err);
        pending.clear();
        if (rc < 0)
            break;
    }
    return 0;
}

} // namespace slang::driver
