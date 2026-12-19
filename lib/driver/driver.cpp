/// @file
/// @brief Runs the commands of `slangc` from source text to result.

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

/// @brief Names the archives that a program is linked with.
/// @param sanitizer What the program is checked with.
/// @return Paths below the library directory of a build.
std::vector<std::filesystem::path> runtime_archives(codegen::Sanitizer sanitizer)
{
    switch (sanitizer) {
    case codegen::Sanitizer::Address: return {"runtime/libslang_rt_asan.a"};
    case codegen::Sanitizer::Thread: return {"runtime/libslang_rt_tsan.a"};
    case codegen::Sanitizer::None: break;
    }
    return {"runtime/libslang_rt.a", "bigint/libslang_bigint.a"};
}

/// @brief Finds the archives that a program is linked with: in the directory
///        `SLANG_LIB_DIR`, in this build, or beside an installed `slangc`.
/// @param sanitizer What the program is checked with.
/// @return The archives; empty when no directory has all of them.
std::vector<std::filesystem::path>
find_runtime_archives(codegen::Sanitizer sanitizer)
{
    std::vector<std::filesystem::path> bases;
    if (const char* env_lib = std::getenv("SLANG_LIB_DIR"))
        bases.emplace_back(env_lib);
    if (const auto exe_dir = get_self_exe_dir(); !exe_dir.empty()) {
        bases.push_back(exe_dir / "../../lib");
        bases.push_back(exe_dir / "../lib");
    }
    const auto names = runtime_archives(sanitizer);
    for (const auto& base : bases) {
        for (const bool is_flat : {false, true}) {
            std::vector<std::filesystem::path> found;
            for (const auto& name : names) {
                auto path = base / (is_flat ? name.filename() : name);
                std::error_code ec;
                if (std::filesystem::exists(path, ec))
                    found.push_back(std::move(path));
            }
            if (found.size() == names.size())
                return found;
        }
    }
    return {};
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
    /// @param cache Where compiled modules are kept, and how many.
    Compilation(const DriverOptions& options, const source::SourceBuffer& buffer,
                std::ostream& out, std::ostream& err, support::Logger& logger,
                CacheSettings cache)
        : options_(options), buffer_(buffer), out_(out), err_(err),
          logger_(logger), cache_(std::move(cache))
    {
    }

    /// @brief Runs every stage that the command needs.
    /// @return Exit status, as for Driver::run().
    int run()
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

private:
    /// @brief Tells whether the command is `build --emit=` @p e.
    /// @param e What to make.
    /// @return `true` when it is.
    [[nodiscard]] bool emits(Emit e) const
    {
        return options_.command == Command::Build && options_.emit == e;
    }

    /// @brief Gives the stream for text that `--emit` names.
    /// @return The file of `-o`, or standard output; `-o -` also names it.
    std::ostream& text()
    {
        if (options_.output_path.empty() || options_.output_path == "-")
            return out_;
        if (!file_out_.is_open())
            file_out_.open(options_.output_path);
        return file_out_;
    }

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

    /// @brief Says where to read more about the first error.
    ///
    /// Only for rules of the language: the pages about syntax and imports say
    /// little more than the message does.
    void suggest_explain()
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

    /// @brief Prints the tokens of the file.
    /// @return Exit status.
    int dump_tokens()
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

    /// @brief Builds and runs the tests that the command line names.
    /// @return Exit status.
    int test()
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
                                     .fail_fast = options_.fail_fast},
                                    out_);
        std::filesystem::remove_all(directory, ec);
        return status;
    }

    /// @brief Writes an executable that runs the test whose index it is given.
    /// @param hir Checked modules.
    /// @param tests Tests, in the order of their index.
    /// @param exe Where to write it.
    /// @return Exit status.
    int build_tests(const hir::HirModule& hir, std::span<const TestCase> tests,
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
            emits(Emit::Exe);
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

    /// @brief Returns how to emit IR, as far as the command line says.
    codegen::EmitOptions emit_options() const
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

    /// @brief Makes the optimised IR of the program.
    /// @param backend Owner of the LLVM context.
    /// @param hir Checked program.
    /// @param emit_opts What to emit.
    /// @return The IR, or null after reporting a fault.
    std::unique_ptr<llvm::Module>
    make_ir(codegen::LlvmBackendContext& backend, const hir::HirModule& hir,
            const codegen::EmitOptions& emit_opts)
    {
        auto module = codegen::emit_llvm_ir(backend, hir, emit_opts, &logger_);
        if (!module) {
            fail("codegen", module.error());
            return nullptr;
        }
        if (auto res = codegen::run_optimization_pipeline(
                **module, options_.opt_level, &logger_, options_.sanitizer);
            !res) {
            fail("opt", res.error());
            return nullptr;
        }
        return std::move(*module);
    }

    /// @brief Lists the library modules whose code the program contains.
    /// @param hir Checked program.
    /// @return Their canonical names.
    static std::set<std::string> libraries_of(const hir::HirModule& hir)
    {
        std::set<std::string> libraries;
        for (const auto& fn : hir.functions) {
            if (!fn.module.empty() && fn.body != nullptr)
                libraries.insert(fn.module);
        }
        return libraries;
    }

    /// @brief Says how to emit one library module.
    /// @param program How the program's own module is emitted.
    /// @param name Canonical name of the library module.
    /// @return The same options without an entry, for @p name.
    static codegen::EmitOptions library_options(codegen::EmitOptions program,
                                                const std::string& name)
    {
        program.unit = name;
        program.emit_entry_shim = false;
        program.emit_run_entry = false;
        program.tests.clear();
        return program;
    }

    /// @brief Compiles one unit of the program to an object or to bitcode.
    /// @param hir Checked program.
    /// @param opts Which unit, and how.
    /// @param object Where to write it.
    /// @param thin Write bitcode for ThinLTO instead of machine code.
    /// @return Exit status.
    int compile_unit(const hir::HirModule& hir, const codegen::EmitOptions& opts,
                     const std::filesystem::path& object, bool thin)
    {
        const std::string error =
            driver::compile_unit(hir, opts, object, unit_target(thin), &logger_);
        return error.empty() ? 0 : fail("codegen", error);
    }

    /// @brief Says how this build compiles units.
    /// @param thin Bitcode for ThinLTO instead of machine code.
    /// @return Level, sanitizer, and @p thin.
    UnitTarget unit_target(bool thin) const
    {
        return {.level = options_.opt_level, .sanitizer = options_.sanitizer, .thin = thin};
    }

    /// @brief Finds or makes the object of each library module the program uses.
    /// @param hir Checked program.
    /// @param emit_opts How the program's own module is emitted.
    /// @param directory The cache.
    /// @param thin Bitcode for ThinLTO instead of machine code.
    /// @return The objects, or the exit status after a failure.
    std::expected<std::vector<std::filesystem::path>, int>
    library_objects(const hir::HirModule& hir, const codegen::EmitOptions& emit_opts,
                    const std::filesystem::path& directory, bool thin)
    {
        ModuleKeys keys(modules_, hir, code_options());
        std::vector<std::filesystem::path> objects;
        // What is missing is compiled on all cores, each module in its own
        // LLVM context; the HIR is only read.
        struct Missing {
            std::string name;
            std::filesystem::path object;
            std::filesystem::path partial;
            std::string error;
        };
        std::vector<Missing> missing;
        for (const std::string& name : libraries_of(hir)) {
            const auto object = cached_object(directory, keys.key(name), thin);
            if (usable_object(object)) {
                logger_.info(support::LogCategory::Driver, "reused " + name);
                touch_object(object);
                objects.push_back(object);
                continue;
            }
            logger_.info(support::LogCategory::Driver, "compiled " + name);
            std::error_code ec;
            std::filesystem::create_directories(object.parent_path(), ec);
            // Written under a name of its own and renamed, so that builds at
            // the same time never see half an object.
            auto partial = object;
            partial += support::format(".{}.tmp", ::getpid());
            missing.push_back({name, object, partial, {}});
        }
        parallel_for(missing.size(), [&](std::size_t i) {
            Missing& m = missing[i];
            m.error = driver::compile_unit(hir, library_options(emit_opts, m.name),
                                           m.partial, unit_target(thin), nullptr);
        });
        for (Missing& m : missing) {
            if (!m.error.empty())
                return std::unexpected(fail("codegen", m.error));
            std::error_code ec;
            std::filesystem::rename(m.partial, m.object, ec);
            objects.push_back(ec ? m.partial : m.object);
        }
        return objects;
    }

    /// @brief Builds an executable from one object per module, taking the
    ///        objects of library modules from the cache when they are there.
    /// @param hir Checked program.
    /// @param emit_opts How to emit the program's own module.
    /// @param directory The cache.
    /// @param exe Where to write the executable.
    /// @return Exit status.
    int build_incrementally(const hir::HirModule& hir,
                            codegen::EmitOptions emit_opts,
                            const std::filesystem::path& directory,
                            const std::filesystem::path& exe)
    {
        // Optimised modules stay bitcode until ThinLTO links them.
        const bool thin = options_.opt_level != codegen::OptLevel::O0;
        std::filesystem::path own = exe;
        own += thin ? ".slang.tmp.bc" : ".slang.tmp.o";
        emit_opts.unit = std::string();
        if (const int status = compile_unit(hir, emit_opts, own, thin); status != 0)
            return status;
        auto objects = library_objects(hir, emit_opts, directory, thin);
        if (!objects)
            return objects.error();
        objects->insert(objects->begin(), own);
        int status = 0;
        std::error_code ec;
        if (thin) {
            std::string work =
                (std::filesystem::temp_directory_path(ec) / "slangc-thin-XXXXXX")
                    .string();
            if (::mkdtemp(work.data()) == nullptr)
                return fail("link", "cannot make a temporary directory");
            prepare_threads(); // ThinLTO's threads use LLVM too.
            const auto linked = codegen::thin_link(
                *objects, work, options_.opt_level, thin_cache(directory), &logger_);
            status = linked ? link(*linked, exe) : fail("link", linked.error());
            std::filesystem::remove_all(work, ec);
        } else {
            status = link(*objects, exe);
        }
        std::filesystem::remove(own, ec);
        trim_cache(directory, cache_.limit);
        return status;
    }

    /// @brief Runs the program's own module in the JIT, with the objects of
    ///        the library modules from the cache.
    /// @param hir Checked program.
    /// @param emit_opts How to emit the program's own module.
    /// @param directory The cache.
    /// @return Exit status of the program.
    int run_with_objects(const hir::HirModule& hir, codegen::EmitOptions emit_opts,
                         const std::filesystem::path& directory)
    {
        emit_opts.unit = std::string();
        auto objects = library_objects(hir, emit_opts, directory, false);
        if (!objects)
            return objects.error();
        trim_cache(directory, cache_.limit);
        codegen::LlvmBackendContext backend(&logger_);
        auto module = make_ir(backend, hir, emit_opts);
        if (module == nullptr)
            return 1;
        return execute(backend, std::move(module), *objects);
    }

    /// @brief Builds the program as build_incrementally() does and runs it in
    ///        place of this process, with this process's terminal.
    /// @param hir Checked program.
    /// @param emit_opts How to emit the program's own module, with its `main`.
    /// @param directory The cache, which keeps the executable for next time.
    /// @return Exit status, only when building or starting failed.
    int run_built(const hir::HirModule& hir, const codegen::EmitOptions& emit_opts,
                  const std::filesystem::path& directory)
    {
        const auto exe = cached_executable(directory, buffer_.name(), "run");
        std::error_code ec;
        std::filesystem::create_directories(exe.parent_path(), ec);
        // Built under a name of its own, so that another run of the same
        // program never starts half an executable.
        auto partial = exe;
        partial += support::format(".{}.tmp", ::getpid());
        if (const int status = build_incrementally(hir, emit_opts, directory, partial);
            status != 0) {
            std::filesystem::remove(partial, ec);
            return status;
        }
        std::filesystem::rename(partial, exe, ec);
        const std::filesystem::path& program = ec ? partial : exe;
        const std::string name(buffer_.name());
        std::vector<char*> args{const_cast<char*>(name.c_str())};
        for (const auto& arg : options_.run_args)
            args.push_back(const_cast<char*>(arg.c_str()));
        args.push_back(nullptr);
        std::cout.flush();
        std::cerr.flush();
        ::execv(program.c_str(), args.data());
        return fail("run", support::format("cannot start {}: {}", program.string(),
                                           std::strerror(errno)));
    }

    /// @brief Describes every option that changes the code of a module.
    /// @return One line, for ModuleKeys.
    std::string code_options() const
    {
        return support::format(
            "O{} overflow={} sanitizer={} g={} fp={} profile={}{}{} instrument={} "
            "trace={} target={} cpu={}{}",
            static_cast<int>(options_.opt_level), checks_overflow(options_),
            static_cast<int>(options_.sanitizer), options_.emit_debug_info,
            options_.frame_pointers, options_.profile_alloc,
            options_.profile_region, options_.profile_coro,
            options_.instrument_functions, static_cast<int>(trace_level(options_)),
            codegen::target_triple(), codegen::target_cpu().name, codegen::target_cpu().features);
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
    /// @param exe Where to write it.
    /// @return Exit status.
    int write_executable(llvm::Module& module, const std::filesystem::path& exe)
    {
        std::filesystem::path object = exe;
        object += ".slang.tmp.o";
        if (auto res = codegen::emit_object_file(module, object,
                                                 options_.opt_level, &logger_);
            !res)
            return fail("obj", res.error());
        const int status = link({object}, exe);
        std::error_code ec;
        std::filesystem::remove(object, ec);
        return status;
    }

    /// @brief Links objects with the runtime into an executable.
    /// @param objects The program's objects.
    /// @param exe Where the executable goes.
    /// @return Exit status.
    int link(const std::vector<std::filesystem::path>& objects,
             const std::filesystem::path& exe)
    {
        const auto libraries = find_runtime_archives(options_.sanitizer);
        if (libraries.empty()) {
            std::string message = "cannot find";
            for (const auto& name : runtime_archives(options_.sanitizer))
                message += " " + name.filename().string();
            return fail("link", message + " (set SLANG_LIB_DIR)");
        }
        const auto linked = codegen::link_native_executable(
            objects, libraries, exe, &logger_, options_.sanitizer,
            trace_level(options_) == TraceLevel::None);
        if (!linked)
            return fail("link", linked.error());
        return 0;
    }

    /// @brief Prints the sizes of the program's types and stack frames.
    ///
    /// LLVM knows a frame only once it has made machine code, so an object is
    /// made in a temporary directory and thrown away.
    /// @param hir Checked program.
    /// @param module LLVM IR of the program.
    /// @return Exit status.
    int write_layout(const hir::HirModule& hir, llvm::Module& module)
    {
        std::error_code ec;
        std::string directory =
            (std::filesystem::temp_directory_path(ec) / "slangc-layout-XXXXXX")
                .string();
        if (::mkdtemp(directory.data()) == nullptr)
            return fail("layout", "cannot make a temporary directory");
        const std::filesystem::path dir(directory);
        const auto made = codegen::emit_object_file(
            module, dir / "layout.o", options_.opt_level, &logger_,
            dir / "layout.su");
        std::string usage;
        if (made) {
            std::ifstream file(dir / "layout.su");
            usage.assign(std::istreambuf_iterator<char>(file),
                         std::istreambuf_iterator<char>());
        }
        std::filesystem::remove_all(dir, ec);
        if (!made)
            return fail("obj", made.error());
        // What the standard library declares, and what the compiler makes
        // itself, would bury the program's own types.
        const auto shown = [](std::string_view name) {
            return !name.starts_with("std.") && !name.contains('$') &&
                   !name.starts_with("__");
        };
        codegen::print_layout(hir, module, codegen::read_stack_usage(usage),
                              shown, text());
        return 0;
    }

    /// @brief Runs the program inside this process.
    /// @param backend Owner of the LLVM context.
    /// @param module LLVM IR of the program.
    /// @param objects Machine code of other modules that it calls.
    /// @return Exit status of the program.
    int execute(codegen::LlvmBackendContext& backend,
                std::unique_ptr<llvm::Module> module,
                std::span<const std::filesystem::path> objects = {})
    {
        const std::string name(buffer_.name());
        std::vector<const char*> args{name.c_str()};
        for (const auto& arg : options_.run_args)
            args.push_back(arg.c_str());
        slang_rt_set_args(static_cast<std::int32_t>(args.size()), args.data());

        auto jit = codegen::JitEngine::create(
            &logger_, trace_level(options_) != TraceLevel::None);
        if (!jit)
            return fail("jit", jit.error());
        if (auto res =
                (*jit)->add_module(std::move(module), backend.take_context());
            !res)
            return fail("jit", res.error());
        for (const auto& object : objects) {
            if (auto res = (*jit)->add_object(object); !res)
                return fail("jit", res.error());
        }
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
    CacheSettings cache_; ///< Where compiled modules are kept.
    std::ofstream file_out_; ///< The file of `-o` for text, once opened.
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

std::expected<void, std::string> Driver::settings_from_project()
{
    const std::filesystem::path dir =
        options_.input_files.empty() || options_.command == Command::Test
            ? std::filesystem::path()
            : std::filesystem::path(options_.input_files.front()).parent_path();
    const auto cfg = build_search_config(dir, options_.std_path);
    std::error_code ec;
    const auto toml = cfg.project_root / "slang.toml";
    if (cfg.project_root.empty() || !std::filesystem::exists(toml, ec))
        return apply_build_settings(options_, nullptr);
    // Read again here, so that a mistake in it is reported.
    auto manifest = module::load_manifest_file(toml);
    if (!manifest)
        return std::unexpected(manifest.error());
    return apply_build_settings(options_, &*manifest);
}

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
        print_usage(out, options_.help_topic);
        return 0;
    }
    if (options_.command == Command::Version) {
        out << version_text() << '\n';
        return 0;
    }
    if (options_.command == Command::Explain)
        return diag::explain_codes(options_.input_files, out, err);
    if (auto applied = settings_from_project(); !applied) {
        err << "error: " << applied.error() << '\n';
        return 2;
    }
    if (auto target = select_code_target(options_); !target) {
        err << "error: " << target.error() << '\n';
        return 2;
    }
    // Read once, before anything is compiled, so that a wrong limit is
    // reported even when the cache is not needed.
    const std::filesystem::path first_dir =
        options_.input_files.empty() || options_.command == Command::Test
            ? std::filesystem::path()
            : std::filesystem::path(options_.input_files.front()).parent_path();
    auto cache = cache_settings(options_.cache_dir, options_.cache_limit,
                                build_search_config(first_dir, options_.std_path));
    if (!cache) {
        err << "error: " << cache.error() << '\n';
        return 1;
    }
    if (options_.command == Command::Cache)
        return cache_command(*cache, options_.cache_clean, options_.cache_trim, out, err);
    if (options_.command == Command::Repl) {
        ReplSession repl(&logger);
        return repl.run(in, out, err);
    }

    if (options_.command == Command::Test) {
        const source::SourceBuffer none("", "");
        return Compilation(options_, none, out, err, logger, *cache).run();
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
            Compilation(options_, buffer, out, err, logger, *cache).run();
        if (result != 0)
            status = result;
    }
    return status;
}

} // namespace slang::driver
