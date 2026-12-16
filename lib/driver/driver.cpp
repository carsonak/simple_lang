/// @file
/// @brief Runs the commands of `slangc` from source text to result.

#include "slang/driver/driver.hpp"

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <memory>
#include <span>
#include <system_error>
#include <utility>
#include <variant>

#include "module_loader.hpp"
#include "slang/ast/ast_printer.hpp"
#include "slang/codegen/ir_emitter.hpp"
#include "slang/codegen/jit_engine.hpp"
#include "slang/codegen/llvm_context.hpp"
#include "slang/codegen/object_emitter.hpp"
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

namespace slang::driver {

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

/// @brief Locates `libslang_rt.a` and `libslang_bigint.a` for AOT linking.
/// @param out_rt Output path to `libslang_rt.a`.
/// @param out_bi Output path to `libslang_bigint.a`.
/// @return `true` if both static libraries were found.
bool find_runtime_archives(std::filesystem::path& out_rt,
                           std::filesystem::path& out_bi)
{
    std::error_code ec;
    auto check_base = [&](const std::filesystem::path& base) -> bool {
        const auto rt1 = base / "runtime/libslang_rt.a";
        const auto bi1 = base / "bigint/libslang_bigint.a";
        if (std::filesystem::exists(rt1, ec) &&
            std::filesystem::exists(bi1, ec)) {
            out_rt = rt1;
            out_bi = bi1;
            return true;
        }
        const auto rt2 = base / "libslang_rt.a";
        const auto bi2 = base / "libslang_bigint.a";
        if (std::filesystem::exists(rt2, ec) &&
            std::filesystem::exists(bi2, ec)) {
            out_rt = rt2;
            out_bi = bi2;
            return true;
        }
        return false;
    };

    if (const char* env_lib = std::getenv("SLANG_LIB_DIR")) {
        if (check_base(std::filesystem::path(env_lib)))
            return true;
    }
    const auto exe_dir = get_self_exe_dir();
    if (!exe_dir.empty()) {
        if (check_base(exe_dir / "../../lib"))
            return true;
        if (check_base(exe_dir / "../lib"))
            return true;
    }
    return false;
}

/// @brief Compiles one file as far as the command asks.
class Compilation {
public:
    /// @brief Prepares the compilation of one file.
    /// @param options Parsed command line.
    /// @param buffer Entry file.
    /// @param out Receives what the command prints.
    /// @param err Receives errors and warnings.
    /// @param logger Receives trace messages.
    Compilation(const DriverOptions& options, const source::SourceBuffer& buffer,
                std::ostream& out, std::ostream& err, support::Logger& logger)
        : options_(options), buffer_(buffer), out_(out), err_(err),
          logger_(logger)
    {
    }

    /// @brief Runs every stage that the command needs.
    /// @return Exit status, as for Driver::run().
    int run()
    {
        if (options_.command == Command::DumpTokens)
            return dump_tokens();

        parser::Parser parser(buffer_, diags_, &logger_);
        const auto parsed = parser.parse_program();
        if (diags_.has_errors())
            return report();
        if (options_.command == Command::DumpAst) {
            ast::print_ast(parsed.program, out_);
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
        if (options_.command == Command::DumpHir)
            hir::print_hir(hir, out_);
        if (options_.command == Command::Check ||
            options_.command == Command::DumpHir)
            return 0;
        return generate(hir);
    }

private:
    /// @brief Writes an error that belongs to no place in the source.
    /// @param stage Stage that failed.
    /// @param message What went wrong.
    /// @return `1`, the exit status.
    int fail(std::string_view stage, std::string_view message)
    {
        err_ << "error[" << stage << "]: " << message << '\n';
        return 1;
    }

    /// @brief Writes the errors and warnings found so far.
    /// @return `1` when there is an error among them, otherwise `0`.
    int report()
    {
        for (const auto& d : diags_.diagnostics()) {
            const std::uint32_t file = d.span.start.file;
            const source::SourceBuffer& source =
                file == 0 ? buffer_ : *modules_.buffers.at(file - 1);
            if (options_.error_format == diag::ErrorFormat::Short)
                diag::render_short(d, source, err_);
            else
                diag::render_diagnostic(d, source, err_);
        }
        return diags_.has_errors() ? 1 : 0;
    }

    /// @brief Prints the tokens of the file.
    /// @return Exit status.
    int dump_tokens()
    {
        lexer::Lexer lex(
            buffer_, diags_, &logger_,
            lexer::LexerOptions{.emit_comments = options_.emit_comments});
        const auto tokens = lex.tokenize_all();
        if (report() != 0)
            return 1;
        for (const auto& tok : tokens) {
            if (tok.kind != lexer::TokenKind::EndOfFile)
                out_ << lexer::format_token(tok) << '\n';
        }
        return 0;
    }

    /// @brief Checks the program.
    /// @param program Parsed entry file.
    /// @return The HIR, not usable when an error was reported.
    hir::HirModule analyze(const ast::Program& program)
    {
        sema::SemanticAnalyzer analyzer(diags_, &logger_);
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
            (options_.command == Command::Build && !options_.emit_obj);
        if (!diags_.has_errors())
            check_entry_point(hir, needs_main, diags_);
        return hir;
    }

    /// @brief Lowers the program to LLVM IR and prints, writes, or runs it.
    /// @param hir Checked program.
    /// @return Exit status.
    int generate(const hir::HirModule& hir)
    {
        codegen::LlvmBackendContext backend(&logger_);
        codegen::EmitOptions emit_opts{
            .emit_entry_shim =
                options_.command == Command::Build && !options_.emit_obj,
            .emit_run_entry = options_.command == Command::Run,
            .emit_debug_info = options_.emit_debug_info,
            .frame_pointers = options_.frame_pointers,
            .profile_alloc = options_.profile_alloc,
            .profile_region = options_.profile_region,
            .profile_coro = options_.profile_coro,
            .instrument_functions = options_.instrument_functions,
            .source_filename = std::string(buffer_.name()),
        };
        for (const auto& file : modules_.buffers)
            emit_opts.imported_filenames.emplace_back(file->name());
        auto module = codegen::emit_llvm_ir(backend, hir, emit_opts, &logger_);
        if (!module)
            return fail("codegen", module.error());
        if (auto res = codegen::run_optimization_pipeline(
                **module, options_.opt_level, &logger_);
            !res)
            return fail("opt", res.error());

        if (options_.command == Command::DumpIr) {
            out_ << backend.emit_ir_string(**module);
            return 0;
        }
        if (options_.command == Command::Run)
            return execute(backend, std::move(*module));
        return options_.emit_obj ? write_object(hir, **module)
                                 : write_executable(**module);
    }

    /// @brief Writes an object file and the `.slmod` beside it.
    /// @param hir Checked program.
    /// @param module Its LLVM IR.
    /// @return Exit status.
    int write_object(const hir::HirModule& hir, llvm::Module& module)
    {
        const std::filesystem::path object =
            options_.output_path.empty() ? "module.o" : options_.output_path;
        if (auto res = codegen::emit_object_file(module, object,
                                                 options_.opt_level, &logger_);
            !res)
            return fail("obj", res.error());
        std::filesystem::path interface = object;
        interface.replace_extension(".slmod");
        const auto slmod = module::extract_slmod(
            hir, module::compute_source_hash(buffer_.content()));
        if (auto res = module::write_slmod_file(slmod, interface); !res)
            return fail("slmod", res.error());
        return 0;
    }

    /// @brief Writes an executable.
    /// @param module LLVM IR of the program.
    /// @return Exit status.
    int write_executable(llvm::Module& module)
    {
        const std::filesystem::path exe =
            options_.output_path.empty() ? "a.out" : options_.output_path;
        std::filesystem::path runtime;
        std::filesystem::path bigint;
        if (!find_runtime_archives(runtime, bigint))
            return fail("link", "could not locate libslang_rt.a and "
                                "libslang_bigint.a (set SLANG_LIB_DIR)");

        std::filesystem::path object = exe;
        object += ".slang.tmp.o";
        if (auto res = codegen::emit_object_file(module, object,
                                                 options_.opt_level, &logger_);
            !res)
            return fail("obj", res.error());
        const std::vector objects{object};
        const std::vector libraries{runtime, bigint};
        const auto linked = codegen::link_native_executable(objects, libraries,
                                                            exe, &logger_);
        std::error_code ec;
        std::filesystem::remove(object, ec);
        if (!linked)
            return fail("link", linked.error());
        return 0;
    }

    /// @brief Runs the program inside this process.
    /// @param backend Owner of the LLVM context.
    /// @param module LLVM IR of the program.
    /// @return Exit status of the program.
    int execute(codegen::LlvmBackendContext& backend,
                std::unique_ptr<llvm::Module> module)
    {
        const std::string name(buffer_.name());
        std::vector<const char*> args{name.c_str()};
        for (const auto& arg : options_.run_args)
            args.push_back(arg.c_str());
        slang_rt_set_args(static_cast<std::int32_t>(args.size()), args.data());

        auto jit = codegen::JitEngine::create(&logger_);
        if (!jit)
            return fail("jit", jit.error());
        if (auto res =
                (*jit)->add_module(std::move(module), backend.take_context());
            !res)
            return fail("jit", res.error());
        const auto status = (*jit)->run_i64(codegen::kRunEntry);
        if (!status)
            return fail("jit", status.error());
        return static_cast<int>(*status);
    }

    const DriverOptions& options_;
    const source::SourceBuffer& buffer_;
    std::ostream& out_;
    std::ostream& err_;
    support::Logger& logger_;
    diag::DiagnosticEngine diags_;
    LoadedModules modules_;
};

/// @brief Finds the program of the project around the current directory.
/// @return `main.sl` in the entry directory that `slang.toml` names, or why
///         there is none.
std::expected<std::string, std::string> project_entry_file()
{
    const auto cfg = build_search_config({}, {});
    std::error_code ec;
    if (!std::filesystem::exists(cfg.project_root / "slang.toml", ec))
        return std::unexpected(
            "no input file, and no slang.toml here or in a directory above");
    const auto file = cfg.project_root / cfg.manifest.entry / "main.sl";
    if (!std::filesystem::exists(file, ec))
        return std::unexpected(support::format(
            "no input file, and '{}' does not exist", file.string()));
    return file.string();
}

} // namespace

Driver::Driver(DriverOptions options) : options_(std::move(options)) {}

int Driver::run(std::istream& in, std::ostream& out, std::ostream& err,
                std::ostream* log_sink)
{
    support::Logger logger(
        support::LoggerConfig{
            .level = options_.log_level,
            .categories = options_.log_categories,
        },
        log_sink != nullptr ? log_sink : &err);

    support::ScopedPhaseTimer total_timer(&logger, support::LogCategory::Driver,
                                          "driver_run");

    if (options_.command == Command::Help) {
        print_usage(out, "slangc");
        return 0;
    }
    if (options_.command == Command::Repl) {
        ReplSession repl(&logger);
        return repl.run(in, out, err);
    }

    std::vector<std::string> files = options_.input_files;
    if (files.empty()) {
        auto entry = project_entry_file();
        if (!entry) {
            err << "error: " << entry.error() << '\n';
            return 1;
        }
        files.push_back(*std::move(entry));
    }

    int status = 0;
    for (const auto& path : files) {
        logger.info(support::LogCategory::Driver,
                    support::format("processing '{}'", path));
        std::expected<std::string, std::string> content;
        if (path == "-") {
            content = std::string(std::istreambuf_iterator<char>(in),
                                  std::istreambuf_iterator<char>());
        } else {
            content = read_file_contents(path);
        }
        if (!content) {
            err << "error: " << content.error() << '\n';
            status = 1;
            continue;
        }
        const source::SourceBuffer buffer(path == "-" ? "<stdin>" : path,
                                          std::move(*content));
        const int result =
            Compilation(options_, buffer, out, err, logger).run();
        if (result != 0)
            status = result;
    }
    return status;
}

} // namespace slang::driver
