/// @file
/// @brief Implementation of slang::driver::Driver and CLI argument parsing.

#include "slang/driver/driver.hpp"

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

#include "slang/ast/ast_printer.hpp"
#include "slang/codegen/ir_emitter.hpp"
#include "slang/codegen/jit_engine.hpp"
#include "slang/codegen/llvm_context.hpp"
#include "slang/codegen/object_emitter.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/driver/repl.hpp"
#include "slang/hir/hir_printer.hpp"
#include "slang/lexer/lexer.hpp"
#include "slang/module/lockfile.hpp"
#include "slang/module/manifest.hpp"
#include "slang/module/module_graph.hpp"
#include "slang/module/slmod_io.hpp"
#include "slang/parser/parser.hpp"
#include "slang/runtime/runtime_abi.h"
#include "slang/sema/sema.hpp"
#include "slang/support/format.hpp"
#include "slang/support/logger.hpp"

namespace slang::driver {

namespace {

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

/// @brief Reads an entire file into memory in binary mode without throwing exceptions.
/// @param path Filesystem path to open.
/// @return File contents on success, or a descriptive error message.
std::expected<std::string, std::string> read_file_contents(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return std::unexpected(support::format("failed to open '{}'", path));

    std::string content((std::istreambuf_iterator<char>(file)),
                        std::istreambuf_iterator<char>());
    if (file.bad())
        return std::unexpected(support::format("failed to read '{}'", path));
    return content;
}

/// @brief Returns the directory containing the current `slangc` executable, if available.
/// @return Executable directory path or empty path.
std::filesystem::path get_self_exe_dir()
{
    char buf[4096];
    const ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n <= 0)
        return {};
    buf[n] = '\0';
    return std::filesystem::path(buf).parent_path();
}

/// @brief Locates `slang.toml` / `slang.lock` and builds a ModuleSearchConfig from @p entry_dir.
/// @param entry_dir Directory of the entry source file.
/// @param std_override Optional CLI `--std-path` override.
/// @return Configured ModuleSearchConfig.
module::ModuleSearchConfig
build_search_config(const std::filesystem::path& entry_dir,
                    std::string_view std_override)
{
    module::ModuleSearchConfig cfg;
    std::error_code ec;
    std::filesystem::path cur =
        entry_dir.empty() ? std::filesystem::current_path(ec)
                          : std::filesystem::absolute(entry_dir, ec);
    while (!cur.empty()) {
        if (std::filesystem::exists(cur / "slang.toml", ec)) {
            cfg.project_root = cur;
            if (auto m = module::load_manifest_file(cur / "slang.toml"))
                cfg.manifest = std::move(*m);
            if (std::filesystem::exists(cur / "slang.lock", ec)) {
                if (auto l = module::load_lockfile_file(cur / "slang.lock"))
                    cfg.lockfile = std::move(*l);
            }
            break;
        }
        if (cur == cur.parent_path())
            break;
        cur = cur.parent_path();
    }
    if (cfg.project_root.empty()) {
        // `slangc main.sl` names no directory: look in the current one.
        cfg.project_root = entry_dir.empty() ? "." : entry_dir;
    }

    if (!std_override.empty()) {
        cfg.std_root = std::filesystem::path(std_override);
    } else if (const char* env_std = std::getenv("SLANG_STD_PATH")) {
        cfg.std_root = std::filesystem::path(env_std);
    } else {
        const auto exe_dir = get_self_exe_dir();
        if (!exe_dir.empty() &&
            std::filesystem::exists(exe_dir / "../../std", ec)) {
            cfg.std_root = std::filesystem::weakly_canonical(
                exe_dir / "../../std", ec);
        } else if (!cfg.project_root.empty() &&
                   std::filesystem::exists(cfg.project_root / "std", ec)) {
            cfg.std_root = cfg.project_root / "std";
        } else if (std::filesystem::exists(SLANG_SOURCE_STD_DIR, ec)) {
            // Running from a build directory, wherever it is.
            cfg.std_root = SLANG_SOURCE_STD_DIR;
        }
    }
    return cfg;
}

/// @brief Checks that a program has a `main` with a supported signature (`S0036`).
/// @param mod Analyzed entry module.
/// @param diag Sink for the error.
void check_entry_point(const hir::HirModule& mod, diag::DiagnosticEngine& diag)
{
    const auto main_fn =
        std::ranges::find(mod.functions, "main", &hir::HirFunction::name);
    if (main_fn == mod.functions.end()) {
        diag.report_error("S0036", "the program has no 'main' function", {},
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
        diag.report_error("S0036", "unsupported signature for 'main'",
                          main_fn->span,
                          "it takes no parameters and returns nothing, 'i32', "
                          "'i64', or 'Result![(), E]'");
}

/// @brief Recursively parses imported modules into a topological ImportedModule list.
/// @param entry_prog Entry program AST.
/// @param entry_dir Directory of the entry file.
/// @param std_override Optional `--std-path` override.
/// @param logger Optional compiler logger.
/// @param err Error stream for import/parse errors.
/// @param buffers Storage keeping parsed source buffers alive.
/// @param parsed_storage Storage keeping parsed AST arenas alive.
/// @param out_imports Output topological ImportedModule list.
/// @return `true` on success, `false` on error.
bool load_imported_modules(
    const ast::Program& entry_prog, const std::filesystem::path& entry_dir,
    std::string_view std_override, support::Logger* logger, std::ostream& err,
    std::vector<std::unique_ptr<source::SourceBuffer>>& buffers,
    std::vector<std::unique_ptr<parser::ParseResult>>& parsed_storage,
    std::vector<sema::ImportedModule>& out_imports)
{
    if (entry_prog.imports.empty())
        return true;

    const auto cfg = build_search_config(entry_dir, std_override);
    std::map<std::string, module::ModuleNode> graph;
    std::map<std::string, std::string> alias_for_mod;
    std::map<std::string, std::vector<const ast::Program*>> mod_progs;

    auto join_path = [](std::span<const std::string_view> segs) {
        std::string s;
        for (std::size_t i = 0; i < segs.size(); ++i) {
            if (i > 0) s.push_back('.');
            s += segs[i];
        }
        return s;
    };

    std::vector<std::string> queue;
    module::ModuleNode root_node;
    root_node.name = "__entry__";
    for (const auto& imp : entry_prog.imports) {
        const std::string cname = join_path(imp.path);
        root_node.imports.push_back(cname);
        const std::string alias = imp.alias.empty()
                                      ? std::string(imp.path.back())
                                      : std::string(imp.alias);
        alias_for_mod[cname] = alias;
        queue.push_back(cname);
    }
    graph["__entry__"] = std::move(root_node);

    std::set<std::string> visited;
    std::size_t qi = 0;
    while (qi < queue.size()) {
        const std::string mod_name = queue[qi++];
        if (!visited.insert(mod_name).second)
            continue;
        auto dir_res = module::resolve_import_directory(mod_name, cfg);
        if (!dir_res) {
            err << "error[module]: " << dir_res.error() << '\n';
            return false;
        }
        auto files_res = module::discover_module_files(*dir_res);
        if (!files_res) {
            err << "error[module]: " << files_res.error() << '\n';
            return false;
        }
        module::ModuleNode node;
        node.name = mod_name;
        node.directory = *dir_res;
        node.files = *files_res;

        for (const auto& fpath : node.files) {
            auto txt = read_file_contents(fpath.string());
            if (!txt) {
                err << "error[module]: " << txt.error() << '\n';
                return false;
            }
            buffers.push_back(std::make_unique<source::SourceBuffer>(
                fpath.string(), std::move(*txt),
                static_cast<std::uint32_t>(buffers.size() + 1)));
            diag::DiagnosticEngine fdiag;
            parser::Parser fp(*buffers.back(), fdiag, logger);
            parsed_storage.push_back(
                std::make_unique<parser::ParseResult>(fp.parse_program()));
            if (fdiag.has_errors()) {
                for (const auto& d : fdiag.diagnostics())
                    diag::render_diagnostic(d, *buffers.back(), err, 1);
                return false;
            }
            const auto& prog = parsed_storage.back()->program;
            mod_progs[mod_name].push_back(&prog);
            for (const auto& sub_imp : prog.imports) {
                const std::string sub_name = join_path(sub_imp.path);
                node.imports.push_back(sub_name);
                if (!alias_for_mod.contains(sub_name)) {
                    alias_for_mod[sub_name] = sub_imp.alias.empty()
                                                  ? std::string(sub_imp.path.back())
                                                  : std::string(sub_imp.alias);
                }
                queue.push_back(sub_name);
            }
        }
        graph[mod_name] = std::move(node);
    }

    auto order_res = module::resolve_module_order(graph);
    if (!order_res) {
        err << "error[module]: " << order_res.error() << '\n';
        return false;
    }

    for (const std::string& mname : *order_res) {
        if (mname == "__entry__")
            continue;
        out_imports.push_back(sema::ImportedModule{
            .canonical_name = mname,
            .alias = alias_for_mod.contains(mname) ? alias_for_mod.at(mname)
                                                   : mname,
            .programs = std::move(mod_progs[mname]),
        });
    }
    return true;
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

} // namespace

std::expected<DriverOptions, std::string>
parse_cli_args(int argc, const char* const* argv)
{
    DriverOptions opts;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--") {
            for (int j = i + 1; j < argc; ++j)
                opts.run_args.emplace_back(argv[j]);
            break;
        } else if (arg == "-h" || arg == "--help") {
            opts.show_help = true;
        } else if (arg == "--emit-comments") {
            opts.emit_comments = true;
        } else if (arg == "--dump-tokens") {
            opts.dump_tokens = true;
            opts.dump_tokens_explicit = true;
        } else if (arg == "--no-tokens") {
            opts.dump_tokens = false;
        } else if (arg == "--repl" || (i == 1 && arg == "repl")) {
            opts.run_repl = true;
            opts.dump_tokens = false;
        } else if (arg == "--dump-ast") {
            opts.dump_ast = true;
            opts.dump_tokens = false;
        } else if (arg == "--emit-hir") {
            opts.emit_hir = true;
            opts.dump_tokens = false;
        } else if (arg == "--emit-ir") {
            opts.emit_ir = true;
            opts.dump_tokens = false;
        } else if (arg == "--emit-obj") {
            opts.emit_obj = true;
            opts.dump_tokens = false;
        } else if (i == 1 && arg == "build") {
            opts.build_exe = true;
            opts.dump_tokens = false;
        } else if (arg == "--run" || (i == 1 && arg == "run")) {
            opts.run_jit = true;
            opts.dump_tokens = false;
        } else if (arg == "--std-path" || arg.starts_with("--std-path=")) {
            auto val = consume_flag_value(argc, argv, i, arg, "--std-path");
            if (!val)
                return std::unexpected(val.error());
            opts.std_path = *val;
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
        } else if (arg == "--frame-pointers") {
            opts.frame_pointers = true;
        } else if (arg == "--instrument-functions") {
            opts.instrument_functions = true;
        } else if (arg == "--profile") {
            opts.profile_alloc = true;
            opts.profile_region = true;
            opts.profile_coro = true;
        } else if (arg.starts_with("--profile=")) {
            const std::string_view val = arg.substr(10);
            std::size_t pos = 0;
            while (pos < val.size()) {
                const std::size_t comma = val.find(',', pos);
                const std::string_view item =
                    comma == std::string_view::npos
                        ? val.substr(pos)
                        : val.substr(pos, comma - pos);
                if (item == "alloc")
                    opts.profile_alloc = true;
                else if (item == "region")
                    opts.profile_region = true;
                else if (item == "coro")
                    opts.profile_coro = true;
                else if (item == "all") {
                    opts.profile_alloc = true;
                    opts.profile_region = true;
                    opts.profile_coro = true;
                } else {
                    return std::unexpected(
                        support::format("unknown --profile category '{}'", item));
                }
                if (comma == std::string_view::npos)
                    break;
                pos = comma + 1;
            }
        } else if (arg == "-o" || arg.starts_with("-o=")) {
            auto val = consume_flag_value(argc, argv, i, arg, "-o");
            if (!val)
                return std::unexpected(val.error());
            opts.output_path = *val;
        } else if (arg == "--log-level" || arg.starts_with("--log-level=")) {
            auto val = consume_flag_value(argc, argv, i, arg, "--log-level");
            if (!val)
                return std::unexpected(val.error());
            auto lvl = support::parse_log_level(*val);
            if (!lvl)
                return std::unexpected(lvl.error());
            opts.log_level = *lvl;
        } else if (arg == "--log-filter" || arg.starts_with("--log-filter=")) {
            auto val = consume_flag_value(argc, argv, i, arg, "--log-filter");
            if (!val)
                return std::unexpected(val.error());
            auto cat = support::parse_log_filter(*val);
            if (!cat)
                return std::unexpected(cat.error());
            opts.log_categories = *cat;
        } else if (arg.starts_with('-')) {
            return std::unexpected(support::format("unknown option '{}'", arg));
        } else {
            opts.input_files.emplace_back(arg);
        }
    }
    return opts;
}

void print_usage(std::ostream& out, std::string_view program_name)
{
    out << "Usage: " << program_name << " [options] [files...]\n\n"
        << "Options:\n"
        << "  -h, --help                Show this help message\n"
        << "  --emit-comments           Preserve comment tokens in output\n"
        << "  --dump-tokens             Dump lexical tokens to stdout\n"
        << "  --no-tokens               Suppress token dump on stdout\n"
        << "  --dump-ast                Parse source and print AST\n"
        << "  --emit-hir                Analyze source and emit Typed HIR\n"
        << "  --emit-ir                 Lower to LLVM 21 IR and print\n"
        << "  --emit-obj -o <file.o>    Emit native object file + .slmod cache\n"
        << "  build <file.sl> -o <out>  Compile & link native AOT executable\n"
        << "  --run | run               JIT-compile and execute main() via ORC LLJIT\n"
        << "  --repl | repl             Start interactive LLJIT REPL session\n"
        << "  --std-path=<dir>          Override standard library root directory\n"
        << "  -O0 | -O1 | -O2 | -O3     LLVM PassBuilder optimization level\n"
        << "  -g                        Emit DWARF v5 debug info\n"
        << "  --frame-pointers          Preserve frame pointers on all functions\n"
        << "  --profile[=alloc,region,coro]  Enable runtime telemetry counters\n"
        << "  --instrument-functions    Emit function entry/exit tracing hooks\n"
        << "  --log-level=<lvl>         trace|debug|info|warn|error|off\n"
        << "  --log-filter=<cats>       Comma-separated: driver,source,lexer,parser,sema,hir,module,bigint,codegen,runtime,all\n";
}

Driver::Driver(DriverOptions options) : options_(std::move(options)) {}

int Driver::run_buffer(const source::SourceBuffer& buffer, std::ostream& out,
                       std::ostream& err, support::Logger& logger) const
{
    diag::DiagnosticEngine diags;
    // Files of imported modules; the one with file_id() N is at N - 1.
    std::vector<std::unique_ptr<source::SourceBuffer>> imp_buffers;

    if (options_.dump_ast || options_.emit_hir || options_.emit_ir ||
        options_.emit_obj || options_.build_exe || options_.run_jit) {
        parser::Parser p(buffer, diags, &logger);
        auto parsed = p.parse_program();
        if (options_.dump_ast && !diags.has_errors())
            ast::print_ast(parsed.program, out);

        if ((options_.emit_hir || options_.emit_ir || options_.emit_obj ||
             options_.build_exe || options_.run_jit) &&
            !diags.has_errors()) {
            const std::filesystem::path buf_path(buffer.name());
            const std::filesystem::path entry_dir =
                buf_path.has_parent_path() ? buf_path.parent_path()
                                           : std::filesystem::path{};
            std::vector<std::unique_ptr<parser::ParseResult>> imp_parsed;
            std::vector<sema::ImportedModule> imports;
            if (!load_imported_modules(parsed.program, entry_dir,
                                       options_.std_path, &logger, err,
                                       imp_buffers, imp_parsed, imports)) {
                return 1;
            }

            sema::SemanticAnalyzer analyzer(diags, &logger);
            const ast::Program* entry_ptr = &parsed.program;
            auto hir_mod =
                imports.empty()
                    ? analyzer.analyze(buffer.name(), parsed.program)
                    : analyzer.analyze_with_imports(
                          buffer.name(),
                          std::span<const ast::Program* const>(&entry_ptr, 1),
                          imports);
            if (!diags.has_errors() && (options_.build_exe || options_.run_jit))
                check_entry_point(hir_mod, diags);
            if (!diags.has_errors()) {
                if (options_.emit_hir)
                    hir::print_hir(hir_mod, out);

                if (options_.emit_ir || options_.emit_obj ||
                    options_.build_exe || options_.run_jit) {
                    codegen::LlvmBackendContext backend(&logger);
                    codegen::EmitOptions emit_opts{
                        .emit_entry_shim = options_.build_exe,
                        .emit_run_entry = options_.run_jit,
                        .emit_debug_info = options_.emit_debug_info,
                        .frame_pointers = options_.frame_pointers,
                        .profile_alloc = options_.profile_alloc,
                        .profile_region = options_.profile_region,
                        .profile_coro = options_.profile_coro,
                        .instrument_functions = options_.instrument_functions,
                        .source_filename = std::string(buffer.name()),
                    };
                    for (const auto& imp : imp_buffers)
                        emit_opts.imported_filenames.emplace_back(imp->name());
                    auto llvm_mod = codegen::emit_llvm_ir(
                        backend, hir_mod, emit_opts, &logger);
                    if (!llvm_mod) {
                        err << "error[codegen]: " << llvm_mod.error() << '\n';
                        return 1;
                    }
                    if (auto opt_res = codegen::run_optimization_pipeline(
                            **llvm_mod, options_.opt_level, &logger);
                        !opt_res) {
                        err << "error[opt]: " << opt_res.error() << '\n';
                        return 1;
                    }
                    if (options_.emit_ir)
                        out << backend.emit_ir_string(**llvm_mod);
                    if (options_.emit_obj) {
                        const std::filesystem::path obj_path =
                            options_.output_path.empty() ? "module.o"
                                                         : options_.output_path;
                        if (auto obj_res = codegen::emit_object_file(
                                **llvm_mod, obj_path, options_.opt_level,
                                &logger);
                            !obj_res) {
                            err << "error[obj]: " << obj_res.error() << '\n';
                            return 1;
                        }
                        std::filesystem::path slmod_path = obj_path;
                        slmod_path.replace_extension(".slmod");
                        const auto slmod = module::extract_slmod(
                            hir_mod,
                            module::compute_source_hash(buffer.content()));
                        if (auto sm_res =
                                module::write_slmod_file(slmod, slmod_path);
                            !sm_res) {
                            err << "error[slmod]: " << sm_res.error() << '\n';
                            return 1;
                        }
                    }
                    if (options_.build_exe) {
                        const std::filesystem::path exe_path =
                            options_.output_path.empty() ? "a.out"
                                                         : options_.output_path;
                        std::filesystem::path tmp_obj = exe_path;
                        tmp_obj += ".slang.tmp.o";
                        if (auto obj_res = codegen::emit_object_file(
                                **llvm_mod, tmp_obj, options_.opt_level,
                                &logger);
                            !obj_res) {
                            err << "error[obj]: " << obj_res.error() << '\n';
                            return 1;
                        }
                        std::filesystem::path rt_a;
                        std::filesystem::path bi_a;
                        if (!find_runtime_archives(rt_a, bi_a)) {
                            std::error_code ec;
                            std::filesystem::remove(tmp_obj, ec);
                            err << "error[link]: could not locate libslang_rt.a and libslang_bigint.a (set SLANG_LIB_DIR)\n";
                            return 1;
                        }
                        const std::vector objects{tmp_obj};
                        const std::vector libs{rt_a, bi_a};
                        auto link_res = codegen::link_native_executable(
                            objects, libs, exe_path, &logger);
                        std::error_code ec;
                        std::filesystem::remove(tmp_obj, ec);
                        if (!link_res) {
                            err << "error[link]: " << link_res.error() << '\n';
                            return 1;
                        }
                    }
                    if (options_.run_jit) {
                        const std::string arg0(buffer.name());
                        std::vector<const char*> cargs;
                        cargs.push_back(arg0.c_str());
                        for (const auto& a : options_.run_args)
                            cargs.push_back(a.c_str());
                        slang_rt_set_args(static_cast<int32_t>(cargs.size()),
                                          cargs.data());

                        auto jit = codegen::JitEngine::create(&logger);
                        if (!jit) {
                            err << "error[jit]: " << jit.error() << '\n';
                            return 1;
                        }
                        if (auto add_res = (*jit)->add_module(
                                std::move(*llvm_mod), backend.take_context());
                            !add_res) {
                            err << "error[jit]: " << add_res.error() << '\n';
                            return 1;
                        }
                        auto res = (*jit)->run_i64(codegen::kRunEntry);
                        if (!res) {
                            err << "error[jit]: " << res.error() << '\n';
                            return 1;
                        }
                        out << *res << '\n';
                    }
                }
            }
        }
        for (const auto& d : diags.diagnostics()) {
            const std::uint32_t file = d.span.start.file;
            diag::render_diagnostic(
                d, file == 0 ? buffer : *imp_buffers.at(file - 1), err, 1);
        }
        return diags.has_errors() ? 1 : 0;
    }

    lexer::Lexer lex(buffer, diags, &logger,
                     lexer::LexerOptions{.emit_comments = options_.emit_comments});
    const auto tokens = lex.tokenize_all();

    for (const auto& d : diags.diagnostics())
        diag::render_diagnostic(d, buffer, err, 1);

    if (diags.has_errors())
        return 1;

    if (options_.dump_tokens) {
        for (const auto& tok : tokens) {
            if (tok.kind == lexer::TokenKind::EndOfFile)
                continue;
            out << lexer::format_token(tok) << '\n';
        }
    }
    return 0;
}

int Driver::run_interactive(std::istream& in, std::ostream& out,
                            std::ostream& err, support::Logger& logger) const
{
    std::string pending;
    std::size_t session_id = 1;
    bool exit_code = false;

    while (!exit_code) {
        out << (pending.empty() ? "> " : "... ") << std::flush;
        std::string line;
        if (!std::getline(in, line)) {
            if (!pending.empty()) {
                const source::SourceBuffer buf("<stdin>", pending);
                return run_buffer(buf, out, err, logger);
            }
            break;
        }

        if (pending.empty() && line == "exit")
            break;

        if (!pending.empty())
            pending.push_back('\n');
        pending += line;

        const source::SourceBuffer buf(
            support::format("<stdin:{}>", session_id), pending);
        diag::DiagnosticEngine diags;
        lexer::Lexer lex(buf, diags, &logger,
                         lexer::LexerOptions{
                             .emit_comments = options_.emit_comments});
        const auto tokens = lex.tokenize_all();

        // If the only error is an unclosed block comment, keep accumulating lines
        // under the `... ` continuation prompt until closed or EOF.
        if (lex.has_unclosed_block_comment() && diags.error_count() == 1)
            continue;

        for (const auto& d : diags.diagnostics())
            diag::render_diagnostic(d, buf, err, 1);

        if (!diags.has_errors() && options_.dump_tokens) {
            for (const auto& tok : tokens) {
                if (tok.kind == lexer::TokenKind::EndOfFile)
                    continue;
                out << lexer::format_token(tok) << '\n';
            }
        }

        pending.clear();
        ++session_id;
    }

    return 0;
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

    if (options_.show_help) {
        print_usage(out, "slangc");
        return 0;
    }

    if (options_.input_files.empty()) {
        if (options_.run_repl) {
            ReplSession repl(&logger);
            return repl.run(in, out, err);
        }
        if (options_.interactive)
            return run_interactive(in, out, err, logger);

        std::string content((std::istreambuf_iterator<char>(in)),
                            std::istreambuf_iterator<char>());
        const source::SourceBuffer buf("<stdin>", std::move(content));
        return run_buffer(buf, out, err, logger);
    }

    int status = 0;
    for (const auto& path : options_.input_files) {
        logger.info(support::LogCategory::Driver,
                    support::format("processing '{}'", path));
        auto content = read_file_contents(path);
        if (!content) {
            err << "error: " << content.error() << '\n';
            status = 1;
            continue;
        }
        const source::SourceBuffer buf(path, std::move(*content));
        if (run_buffer(buf, out, err, logger) != 0)
            status = 1;
    }
    return status;
}

} // namespace slang::driver
