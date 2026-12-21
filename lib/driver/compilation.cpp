/// @file
/// @brief The stages of one compilation up to code generation: parsing, checking,
///        reports and tests.

#include "compilation.hpp"

#include "slang/driver/driver.hpp"
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <unistd.h>
#include <cerrno>
#include <cstring>
#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <span>
#include <system_error>
#include <utility>
#include <variant>
#include "build_cache.hpp"
#include "build_profile.hpp"
#include "module_loader.hpp"
#include "test_command.hpp"
#include "unit_compiler.hpp"
#include "slang/ast/ast_printer.hpp"
#include "slang/codegen/ir_emitter.hpp"
#include "slang/codegen/jit_engine.hpp"
#include "slang/codegen/llvm_context.hpp"
#include "slang/codegen/layout_report.hpp"
#include "slang/codegen/object_emitter.hpp"
#include "slang/codegen/target_cpu.hpp"
#include "slang/codegen/thin_lto.hpp"
#include "slang/diag/codes.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/driver/repl.hpp"
#include "slang/hir/hir_printer.hpp"
#include "slang/lexer/lexer.hpp"
#include "slang/module/slmod_io.hpp"
#include "slang/parser/parser.hpp"
#include "slang/runtime/runtime_abi.h"
#include "slang/sema/sema.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/support/format.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/hir/module.hpp"

namespace slang::driver::detail {

using diag::Code;

namespace {

/// @brief Checks that a program has a `main` with a supported signature (`S0036`).
/// @param mod Analyzed entry module.
/// @param is_program Whether it has to have a `main`.
/// @param diag Sink for the error.
void check_entry_point(const hir::HirModule& mod, bool is_program,
                       diag::DiagnosticEngine& diag)
{
    const auto main_fn =
        std::ranges::find(mod.functions, "main", &hir::HirFunction::name);
    if (main_fn == mod.functions.end()) {
        if (!is_program)
            return;
        diag.report(Code::S0036, "the program has no 'main' function", {},
                    "add 'fun main() { ... }'");
        return;
    }
    const hir::TypeTable& types = mod.types;
    const auto* fixed = std::get_if<hir::SignedIntType>(
        &types.get(main_fn->ret_type).kind);
    bool is_supported = main_fn->ret_type == types.void_ty() ||
                        (fixed != nullptr && fixed->bits == 32) ||
                        main_fn->ret_type == types.i64_ty();
    if (const auto* result = std::get_if<hir::EnumType>(
            &types.get(main_fn->ret_type).kind)) {
        const auto& variants = mod.enums[result->enum_id].variants;
        is_supported = variants.size() == 2 && variants[0].name == "Ok" &&
                       variants[0].payload == std::vector{types.void_ty()} &&
                       variants[1].name == "Err" &&
                       variants[1].payload.size() == 1;
    }
    if (!is_supported || !main_fn->params.empty())
        diag.report(Code::S0036, "unsupported signature for 'main'",
                    main_fn->span,
                    "it takes no parameters and returns nothing, 'i32', "
                    "'i64', or 'Result![(), E]'");
}

} // namespace

Compilation::Compilation(const DriverOptions& options, const source::SourceBuffer& buffer,
                         std::ostream& out, std::ostream& err, support::Logger& logger,
                         CacheSettings cache)
    : options_(options), buffer_(buffer), out_(out), err_(err),
      logger_(logger), cache_(std::move(cache))
{
}

int Compilation::run()
{
    if (emits(Emit::Tokens))
        return dump_tokens();
    if (options_.command == Command::Test)
        return test();

    parser::Parser parser(buffer_, diags_, &logger_);
    const auto parsed = parser.parse_program();
    if (diags_.has_errors())
        return report();
    if (emits(Emit::Ast)) {
        ast::print_ast(parsed.program, text());
        return report();
    }

    const std::filesystem::path entry_dir =
        std::filesystem::path(buffer_.name()).parent_path();
    load_imported_modules(parsed.program, entry_dir, options_.std_path,
                          &logger_, diags_, modules_);
    if (diags_.has_errors())
        return report();

    const auto hir = analyze(parsed.program);
    // Before the program runs, so that warnings come first.
    if (report() != 0)
        return 1;
    if (emits(Emit::Hir))
        hir::print_hir(hir, text());
    if (options_.command == Command::Check || emits(Emit::Hir))
        return 0;
    return generate(hir);
}

[[nodiscard]] bool Compilation::emits(Emit e) const
{
    return options_.command == Command::Build && options_.emit == e;
}

std::ostream& Compilation::text()
{
    if (options_.output_path.empty() || options_.output_path == "-")
        return out_;
    if (!file_out_.is_open())
        file_out_.open(options_.output_path);
    return file_out_;
}

int Compilation::fail(std::string_view stage, std::string_view message)
{
    err_ << "error[" << stage << "]: " << message << '\n';
    return 1;
}

int Compilation::report()
{
    // Warnings wait until the errors are fixed, and only concern code
    // that the author wrote.
    const bool errors = diags_.has_errors();
    std::size_t warnings = 0;
    std::size_t unused = 0;
    // What a program built for others does not use is an error there.
    const bool unused_fails =
        options_.command == Command::Build && !options_.allow_unused;
    for (const auto& written : diags_.diagnostics()) {
        diag::Diagnostic d = written;
        const std::uint32_t file = d.span.start.file;
        if (d.severity == diag::DiagnosticSeverity::Warning) {
            if (errors || modules_.foreign_files.contains(file))
                continue;
            if (unused_fails && diag::is_unused_code(d.code)) {
                d.severity = diag::DiagnosticSeverity::Error;
                ++unused;
            } else {
                ++warnings;
            }
        }
        const source::SourceBuffer& source =
            file == 0 ? buffer_ : *modules_.buffers.at(file - 1);
        if (options_.error_format == diag::ErrorFormat::Short)
            diag::render_short(d, source, err_);
        else
            diag::render_diagnostic(d, source, err_);
    }
    suggest_explain();
    if (unused > 0) {
        if (options_.error_format == diag::ErrorFormat::Full)
            err_ << "note: 'slangc build' stops at names that are never used; "
                    "'--allow-unused' lets it go on\n";
        return 1;
    }
    if (warnings > 0 && options_.deny_warnings) {
        // Tools that read the short form see the exit status.
        if (options_.error_format == diag::ErrorFormat::Short)
            return 1;
        err_ << "error: " << warnings
             << (warnings == 1 ? " warning" : " warnings")
             << " and --deny-warnings\n";
        return 1;
    }
    return errors ? 1 : 0;
}

void Compilation::suggest_explain()
{
    if (options_.error_format == diag::ErrorFormat::Short)
        return;
    for (const auto& d : diags_.diagnostics()) {
        const std::string_view code = diag::to_string(d.code);
        if (d.severity == diag::DiagnosticSeverity::Error &&
            code.starts_with('S')) {
            err_ << "'slangc explain " << code << "' shows an example\n";
            return;
        }
    }
}

int Compilation::dump_tokens()
{
    lexer::Lexer lex(
        buffer_, diags_, &logger_,
        lexer::LexerOptions{.emit_comments = false});
    const auto tokens = lex.tokenize_all();
    if (report() != 0)
        return 1;
    for (const auto& tok : tokens) {
        if (tok.kind != lexer::TokenKind::EndOfFile)
            text() << lexer::format_token(tok) << '\n';
    }
    return 0;
}

int Compilation::test()
{
    std::vector<std::string> paths = options_.input_files;
    const bool whole_project = paths.empty();
    std::filesystem::path first = whole_project ? "." : paths.front();
    std::error_code ec;
    if (!std::filesystem::is_directory(first, ec))
        first = first.parent_path();
    const auto cfg = build_search_config(first, options_.std_path);
    if (whole_project)
        paths.push_back(
            std::filesystem::relative(cfg.project_root, ec).string());
    const auto selection = find_test_modules(paths, cfg);
    if (!selection) {
        err_ << "error: " << selection.error() << '\n';
        return 1;
    }
    load_test_modules(selection->modules, cfg, &logger_, diags_, modules_);
    if (diags_.has_errors())
        return report();
    const auto hir = analyze(ast::Program{});
    if (report() != 0)
        return 1;

    std::vector<TestCase> tests;
    for (const auto& fn : hir.functions) {
        if (!fn.is_test || !fn.name.contains(options_.test_filter))
            continue;
        const auto& file = *modules_.buffers.at(fn.span.start.file - 1);
        const std::filesystem::path path(file.name());
        if (!selection->files.empty() &&
            !selection->files.contains(std::filesystem::canonical(path, ec)))
            continue;
        tests.push_back(TestCase{.name = fn.name,
                                 .file = path,
                                 .line = fn.span.start.line,
                                 .traps = fn.traps});
    }
    if (tests.empty()) {
        // A filter that matches nothing is most likely a typing error.
        (options_.test_filter.empty() ? out_ : err_) << "no tests found\n";
        return options_.test_filter.empty() ? 0 : 1;
    }
    std::ranges::sort(tests, {}, [](const TestCase& t) {
        return std::pair(t.file, t.line);
    });
    std::string directory =
        (std::filesystem::temp_directory_path(ec) / "slangc-test-XXXXXX")
            .string();
    if (::mkdtemp(directory.data()) == nullptr)
        return fail("test", "cannot make a temporary directory");
    const auto exe = std::filesystem::path(directory) / "tests";
    int status = build_tests(hir, tests, exe);
    if (status == 0)
        status = run_test_cases(exe, tests,
                                {.timeout = options_.test_timeout,
                                 .fail_fast = options_.fail_fast,
                                 .jobs = options_.test_jobs},
                                out_);
    std::filesystem::remove_all(directory, ec);
    return status;
}

int Compilation::build_tests(const hir::HirModule& hir, std::span<const TestCase> tests,
                             const std::filesystem::path& exe)
{
    codegen::LlvmBackendContext backend(&logger_);
    auto emit_opts = emit_options();
    emit_opts.emit_entry_shim = true;
    for (const TestCase& test : tests)
        emit_opts.tests.push_back(test.name);
    const auto& directory = cache_.directory;
    if (!directory.empty() && (options_.opt_level == codegen::OptLevel::O0 ||
                               options_.sanitizer == codegen::Sanitizer::None))
        return build_incrementally(hir, emit_opts, directory, exe);
    const auto module = make_ir(backend, hir, emit_opts);
    return module != nullptr ? write_executable(*module, exe) : 1;
}

hir::HirModule Compilation::analyze(const ast::Program& program)
{
    sema::SemanticAnalyzer analyzer(diags_, &logger_,
                                    codegen::current_target_info());
    const ast::Program* entry = &program;
    auto hir =
        modules_.imports.empty()
            ? analyzer.analyze(buffer_.name(), program)
            : analyzer.analyze_with_imports(
                  buffer_.name(),
                  std::span<const ast::Program* const>(&entry, 1),
                  modules_.imports);
    const bool needs_main =
        options_.command == Command::Run ||
        emits(Emit::Exe);
    if (!diags_.has_errors())
        check_entry_point(hir, needs_main, diags_);
    return hir;
}

int Compilation::generate(const hir::HirModule& hir)
{
    codegen::LlvmBackendContext backend(&logger_);
    auto emit_opts = emit_options();
    // An object gets the C `main` too, or a program linked by hand would not
    // see its arguments, nor report the error that its `main` returns.
    emit_opts.emit_entry_shim = emits(Emit::Exe) || emits(Emit::Obj);
    emit_opts.emit_run_entry = options_.command == Command::Run;
    // Executables are made from one object per module, reused from the
    // cache. Sanitizers are not yet run through ThinLTO.
    const auto directory = (options_.opt_level == codegen::OptLevel::O0 ||
                            options_.sanitizer == codegen::Sanitizer::None)
                               ? cache_.directory
                               : std::filesystem::path();
    if (!directory.empty() && emits(Emit::Exe) &&
        options_.command == Command::Build)
        return build_incrementally(hir, emit_opts, directory,
                                   options_.output_path.empty()
                                       ? "a.out"
                                       : options_.output_path);
    if (!directory.empty() && options_.command == Command::Run) {
        // Unoptimised, the JIT takes the objects as they are, and that
        // is faster than linking. Optimised ones are linked by ThinLTO.
        if (options_.opt_level == codegen::OptLevel::O0)
            return run_with_objects(hir, emit_opts, directory);
        emit_opts.emit_entry_shim = true;
        emit_opts.emit_run_entry = false;
        return run_built(hir, emit_opts, directory);
    }
    auto module = make_ir(backend, hir, emit_opts);
    if (module == nullptr)
        return 1;

    if (emits(Emit::Ir)) {
        text() << backend.emit_ir_string(*module);
        return 0;
    }
    if (emits(Emit::Layout))
        return write_layout(hir, *module);
    if (options_.command == Command::Run)
        return execute(backend, std::move(module));
    if (emits(Emit::Obj))
        return write_object(hir, *module);
    return write_executable(*module, options_.output_path.empty()
                                         ? "a.out"
                                         : options_.output_path);
}

codegen::EmitOptions Compilation::emit_options() const
{
    codegen::EmitOptions emit_opts{
        .emit_debug_info = options_.emit_debug_info,
        .emit_line_tables = trace_level(options_) == TraceLevel::Lines,
        .frame_pointers = options_.frame_pointers,
        .overflow_checks = checks_overflow(options_),
        .profile_alloc = options_.profile_alloc,
        .profile_region = options_.profile_region,
        .profile_coro = options_.profile_coro,
        .instrument_functions = options_.instrument_functions,
        .sources = {&buffer_},
    };
    for (const auto& file : modules_.buffers)
        emit_opts.sources.push_back(file.get());
    return emit_opts;
}

} // namespace slang::driver::detail
