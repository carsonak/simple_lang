/// @file
/// @brief The stages of one compilation from LLVM IR on: objects, the cache, linking and running.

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
#include "slang/hir/module.hpp"

namespace slang::driver::detail {

using diag::Code;

namespace {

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

} // namespace

std::unique_ptr<llvm::Module>
Compilation::make_ir(codegen::LlvmBackendContext& backend, const hir::HirModule& hir,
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

std::set<std::string> Compilation::libraries_of(const hir::HirModule& hir)
{
    std::set<std::string> libraries;
    for (const auto& fn : hir.functions) {
        if (!fn.module.empty() && fn.body != nullptr)
            libraries.insert(fn.module);
    }
    return libraries;
}

codegen::EmitOptions Compilation::library_options(codegen::EmitOptions program,
                                                  const std::string& name)
{
    program.unit = name;
    program.emit_entry_shim = false;
    program.emit_run_entry = false;
    program.tests.clear();
    return program;
}

int Compilation::compile_unit(const hir::HirModule& hir, const codegen::EmitOptions& opts,
                              const std::filesystem::path& object, bool thin)
{
    const std::string error =
        driver::compile_unit(hir, opts, object, unit_target(thin), &logger_);
    return error.empty() ? 0 : fail("codegen", error);
}

UnitTarget Compilation::unit_target(bool thin) const
{
    return {.level = options_.opt_level, .sanitizer = options_.sanitizer, .thin = thin};
}

std::expected<std::vector<std::filesystem::path>, int>
Compilation::library_objects(const hir::HirModule& hir,
                             const codegen::EmitOptions& emit_opts,
                             const std::filesystem::path& directory, bool thin)
{
    ModuleKeys keys(modules_, hir,
                    support::format("{} coroutines={}", code_options(),
                                    codegen::uses_coroutines(hir)));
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

int Compilation::build_incrementally(const hir::HirModule& hir,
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

int Compilation::run_with_objects(const hir::HirModule& hir, codegen::EmitOptions emit_opts,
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

int Compilation::run_built(const hir::HirModule& hir, const codegen::EmitOptions& emit_opts,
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

std::string Compilation::code_options() const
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

int Compilation::write_object(const hir::HirModule& hir, llvm::Module& module)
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

int Compilation::write_executable(llvm::Module& module, const std::filesystem::path& exe)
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

int Compilation::link(const std::vector<std::filesystem::path>& objects,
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

int Compilation::write_layout(const hir::HirModule& hir, llvm::Module& module)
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

int Compilation::execute(codegen::LlvmBackendContext& backend,
                         std::unique_ptr<llvm::Module> module,
                         std::span<const std::filesystem::path> objects)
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

} // namespace slang::driver::detail
