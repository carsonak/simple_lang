/// @file
/// @brief The stages of one compilation from LLVM IR on: objects, the cache, linking and running.

#include "build_cache.hpp"
#include "build_profile.hpp"
#include "compilation.hpp"
#include "module_loader.hpp"
#include "runtime_archives.hpp"
#include "test_command.hpp"
#include "unit_compiler.hpp"

#include "slang/ast/ast_printer.hpp"
#include "slang/codegen/ir_emitter.hpp"
#include "slang/codegen/jit_engine.hpp"
#include "slang/codegen/layout_report.hpp"
#include "slang/codegen/linker.hpp"
#include "slang/codegen/llvm_context.hpp"
#include "slang/codegen/object_emitter.hpp"
#include "slang/codegen/target_cpu.hpp"
#include "slang/codegen/thin_lto.hpp"
#include "slang/diag/codes.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/driver/driver.hpp"
#include "slang/driver/repl.hpp"
#include "slang/hir/hir_printer.hpp"
#include "slang/hir/module.hpp"
#include "slang/lexer/lexer.hpp"
#include "slang/module/slmod_io.hpp"
#include "slang/parser/parser.hpp"
#include "slang/runtime/runtime_abi.h"
#include "slang/sema/sema.hpp"
#include "slang/source/source_buffer.hpp"
#include "slang/support/format.hpp"

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <span>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <variant>

namespace slang::driver::detail {

std::unique_ptr<llvm::Module> Compilation::make_ir(codegen::LlvmBackendContext& backend,
                                                   const hir::HirModule& hir,
                                                   const codegen::EmitOptions& emit_opts) {
  auto module = codegen::emit_llvm_ir(backend, hir, emit_opts, &logger_);
  if (!module) {
    fail("codegen", module.error());
    return nullptr;
  }
  if (auto res = codegen::run_optimization_pipeline(**module, options_.opt_level, &logger_,
                                                    options_.sanitizer);
      !res) {
    fail("opt", res.error());
    return nullptr;
  }
  return std::move(*module);
}

std::set<std::string> Compilation::libraries_of(const hir::HirModule& hir) {
  std::set<std::string> libraries;
  for (const auto& fn : hir.functions) {
    if (!fn.module.empty() && fn.body != nullptr)
      libraries.insert(fn.module);
  }
  return libraries;
}

codegen::EmitOptions Compilation::library_options(codegen::EmitOptions program,
                                                  const std::string& name) {
  program.unit = name;
  program.emit_entry_shim = false;
  program.emit_run_entry = false;
  program.tests.clear();
  return program;
}

int Compilation::compile_unit(const hir::HirModule& hir, const codegen::EmitOptions& opts,
                              const std::filesystem::path& object, bool thin) {
  const std::string error = driver::compile_unit(hir, opts, object, unit_target(thin), &logger_);
  return error.empty() ? 0 : fail("codegen", error);
}

UnitTarget Compilation::unit_target(bool thin) const {
  return {.level = options_.opt_level, .sanitizer = options_.sanitizer, .thin = thin};
}

std::expected<std::vector<std::filesystem::path>, int>
Compilation::library_objects(const hir::HirModule& hir, const codegen::EmitOptions& emit_opts,
                             const std::filesystem::path& directory, bool thin) {
  ModuleKeys keys(
      modules_, hir,
      support::format("{} coroutines={}", code_options(), codegen::uses_coroutines(hir)));
  std::vector<std::filesystem::path> objects;

  // What is missing is compiled on all cores, each module in its own LLVM context; the HIR is only
  // read.
  struct Missing {
    std::string name;
    std::filesystem::path object;
    std::filesystem::path partial;
    std::string error;
  };

  std::vector<Missing> missing;
  for (const std::string& name : libraries_of(hir)) {
    // In the order of the names, whatever the cache has: the order in the program follows it.
    const auto object = cached_object(directory, keys.key(name), thin);
    objects.push_back(object);
    if (usable_object(object)) {
      logger_.info(support::LogCategory::Driver, "reused " + name);
      touch_object(object);
      continue;
    }
    logger_.info(support::LogCategory::Driver, "compiled " + name);
    std::error_code ec;
    std::filesystem::create_directories(object.parent_path(), ec);
    // Written under a name of its own and renamed, so that builds at the same time never see half
    // an object.
    auto partial = object;
    partial += support::format(".{}.tmp", ::getpid());
    missing.push_back({name, object, partial, {}});
  }
  parallel_for(missing.size(), [&](std::size_t i) {
    Missing& m = missing[i];
    m.error = driver::compile_unit(hir, library_options(emit_opts, m.name), m.partial,
                                   unit_target(thin), nullptr);
  });
  for (Missing& m : missing) {
    if (!m.error.empty())
      return std::unexpected(fail("codegen", m.error));
    std::error_code ec;
    std::filesystem::rename(m.partial, m.object, ec);
    if (ec)
      std::ranges::replace(objects, m.object, m.partial);
  }
  return objects;
}

int Compilation::build_incrementally(const hir::HirModule& hir, codegen::EmitOptions emit_opts,
                                     const std::filesystem::path& directory,
                                     const std::filesystem::path& exe) {
  // Optimised modules stay bitcode until ThinLTO links them.
  const bool thin = options_.opt_level != codegen::OptLevel::O0;
  std::filesystem::path own = exe;
  own += support::format(".{}.slang.tmp.{}", ::getpid(), thin ? "bc" : "o");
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
    std::string work = (std::filesystem::temp_directory_path(ec) / "slangc-thin-XXXXXX").string();
    if (::mkdtemp(work.data()) == nullptr)
      return fail("link", "cannot make a temporary directory");
    prepare_threads(); // ThinLTO's threads use LLVM too.
    const auto linked =
        codegen::thin_link(*objects, work, options_.opt_level, thin_cache(directory), &logger_);
    status = linked ? link(*linked, exe) : fail("link", linked.error());
    std::filesystem::remove_all(work, ec);
  } else {
    status = link(*objects, exe);
  }
  std::filesystem::remove(own, ec);
  trim_cache(directory, cache_.limit, std::array{exe});
  return status;
}

int Compilation::run_with_objects(const hir::HirModule& hir, codegen::EmitOptions emit_opts,
                                  const std::filesystem::path& directory) {
  emit_opts.unit = std::string();
  auto objects = library_objects(hir, emit_opts, directory, false);
  if (!objects)
    return objects.error();
  trim_cache(directory, cache_.limit, *objects);
  codegen::LlvmBackendContext backend(&logger_);
  auto module = make_ir(backend, hir, emit_opts);
  if (module == nullptr)
    return 1;
  return execute(backend, std::move(module), *objects);
}

int Compilation::run_built(const hir::HirModule& hir, const codegen::EmitOptions& emit_opts,
                           const std::filesystem::path& directory) {
  // With and without the files beside it, a file is a different program.
  const auto exe = cached_executable(directory, buffer_.name(),
                                     code_options() + (options_.alone ? " alone" : ""));
  std::error_code ec;
  std::filesystem::create_directories(exe.parent_path(), ec);

  // Built under a name of its own, so that another run of the same program never starts half an
  // executable.
  auto partial = exe;
  partial += support::format(".{}.tmp", ::getpid());
  if (const int status = build_incrementally(hir, emit_opts, directory, partial); status != 0) {
    std::filesystem::remove(partial, ec);
    return status;
  }
#if defined(__linux__)
  // Opened before it gets its name: when another run replaces the file there, with an edited source
  // for example, this one still starts what it built itself.
  const int own = ::open(partial.c_str(), O_PATH | O_CLOEXEC);
#endif
  std::filesystem::rename(partial, exe, ec);
  const std::filesystem::path& program = ec ? partial : exe;
  const std::string name(buffer_.name());
  std::vector<char*> args{const_cast<char*>(name.c_str())};
  for (const auto& arg : options_.run_args)
    args.push_back(const_cast<char*>(arg.c_str()));
  args.push_back(nullptr);
  std::cout.flush();
  std::cerr.flush();
#if defined(__linux__)
  if (own >= 0)
    ::fexecve(own, args.data(), environ); // returns only when it fails, as without /proc
#endif
  ::execv(program.c_str(), args.data());
  return fail("run",
              support::format("cannot start {}: {}", program.string(), std::strerror(errno)));
}

std::string Compilation::code_options() const {
  return support::format("O{} overflow={} sanitizer={} g={} fp={} profile={}{}{} instrument={} "
                         "trace={} target={} cpu={}{}",
                         static_cast<int>(options_.opt_level), checks_overflow(options_),
                         static_cast<int>(options_.sanitizer), options_.emit_debug_info,
                         options_.frame_pointers, options_.profile_alloc, options_.profile_region,
                         options_.profile_coro, options_.instrument_functions,
                         static_cast<int>(trace_level(options_)), codegen::target_triple(),
                         codegen::target_cpu().name, codegen::target_cpu().features);
}

int Compilation::write_object(const hir::HirModule& hir, llvm::Module& module) {
  const std::filesystem::path object =
      options_.output_path.empty() ? "module.o" : options_.output_path;
  codegen::require_fitting_runtime(module, options_.sanitizer);
  if (auto res = codegen::emit_object_file(module, object, options_.opt_level, &logger_); !res)
    return fail("obj", res.error());
  std::filesystem::path interface = object;
  interface.replace_extension(".slmod");
  std::string text(buffer_.content());
  for (std::size_t i = 0; i < modules_.own.size(); ++i) // The program's own files come first.
    text += modules_.buffers[i]->content();
  const auto slmod = module::extract_slmod(hir, module::compute_source_hash(text));
  if (auto res = module::write_slmod_file(slmod, interface); !res)
    return fail("slmod", res.error());
  return 0;
}

int Compilation::write_executable(llvm::Module& module, const std::filesystem::path& exe) {
  std::filesystem::path object = exe;
  object += support::format(".{}.slang.tmp.o", ::getpid());
  if (auto res = codegen::emit_object_file(module, object, options_.opt_level, &logger_); !res)
    return fail("obj", res.error());
  const int status = link({object}, exe);
  std::error_code ec;
  std::filesystem::remove(object, ec);
  return status;
}

int Compilation::link(const std::vector<std::filesystem::path>& objects,
                      const std::filesystem::path& exe) {
  // The target may also be this machine, written out.
  const std::string target = codegen::targets_host() ? "" : options_.target;
  auto runtime = find_runtime_archives(options_.sanitizer, target);
  if (!runtime)
    return fail("link", runtime.error());

  // Written under a name of its own and renamed, so that builds at the same time never leave a
  // mixture. A link or a device is written to instead.
  std::error_code ec;
  const auto place = std::filesystem::symlink_status(exe, ec);
  const bool replaces = !std::filesystem::exists(place) || std::filesystem::is_regular_file(place);
  auto made = exe;
  if (replaces)
    made += support::format(".{}.slang.tmp", ::getpid());
  const auto linked = codegen::link_executable({.objects = objects,
                                                .runtime = *std::move(runtime),
                                                .output = made,
                                                .sanitizer = options_.sanitizer,
                                                .strip = trace_level(options_) == TraceLevel::None,
                                                .target = target,
                                                .linker = options_.linker},
                                               &logger_);
  if (!linked) {
    if (replaces)
      std::filesystem::remove(made, ec);
    return fail("link", linked.error());
  }
  if (replaces) {
    std::filesystem::rename(made, exe, ec);
    if (ec) {
      const std::string why = ec.message();
      std::filesystem::remove(made, ec);
      return fail("link", support::format("cannot write {}: {}", exe.string(), why));
    }
  }
  return 0;
}

int Compilation::write_layout(const hir::HirModule& hir, llvm::Module& module) {
  std::error_code ec;
  std::string directory =
      (std::filesystem::temp_directory_path(ec) / "slangc-layout-XXXXXX").string();
  if (::mkdtemp(directory.data()) == nullptr)
    return fail("layout", "cannot make a temporary directory");
  const std::filesystem::path dir(directory);
  const auto made = codegen::emit_object_file(module, dir / "layout.o", options_.opt_level,
                                              &logger_, dir / "layout.su");
  std::string usage;
  if (made) {
    std::ifstream file(dir / "layout.su");
    usage.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
  }
  std::filesystem::remove_all(dir, ec);
  if (!made)
    return fail("obj", made.error());

  // What the standard library declares, and what the compiler makes itself, would bury the
  // program's own types.
  const auto shown = [](std::string_view name) {
    return !name.starts_with("std.") && !name.contains('$') &&
           !name.starts_with(hir::kInstanceMark);
  };
  codegen::print_layout(hir, module, codegen::read_stack_usage(usage), shown, text());
  return 0;
}

int Compilation::execute(codegen::LlvmBackendContext& backend, std::unique_ptr<llvm::Module> module,
                         std::span<const std::filesystem::path> objects) {
  const std::string name(buffer_.name());
  std::vector<const char*> args{name.c_str()};
  for (const auto& arg : options_.run_args)
    args.push_back(arg.c_str());
  slang_rt_set_args(static_cast<std::int32_t>(args.size()), args.data());

  auto jit = codegen::JitEngine::create(&logger_, trace_level(options_) != TraceLevel::None);
  if (!jit)
    return fail("jit", jit.error());
  if (auto res = (*jit)->add_module(std::move(module), backend.take_context()); !res)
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
