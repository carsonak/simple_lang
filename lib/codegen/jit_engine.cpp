/// @file
/// @brief Implementation of LLVM 21 ORC `LLJIT` execution engine with bound `slang_rt` symbols.

#include "slang/codegen/jit_engine.hpp"

#include "runtime_functions.hpp"

#include "slang/runtime/runtime_abi.h"
#include "slang/support/format.hpp"
#include "slang/support/logger.hpp"

#include <llvm/ExecutionEngine/Orc/Core.h>
#include <llvm/ExecutionEngine/Orc/Debugging/DebuggerSupport.h>
#include <llvm/ExecutionEngine/Orc/LLJIT.h>
#include <llvm/ExecutionEngine/Orc/ThreadSafeModule.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/Support/TargetSelect.h>

#include <mutex>
#include <utility>

namespace slang::codegen {

namespace {

/// @brief Ensures LLVM native JIT target registries are initialized once per process.
void init_native_jit_once() {
  static std::once_flag flag;
  std::call_once(flag, []() {
    llvm::InitializeNativeTarget();
    llvm::InitializeNativeTargetAsmPrinter();
    llvm::InitializeNativeTargetAsmParser();
  });
}

/// @brief Converts an `llvm::Error` into a human-readable string without exceptions.
/// @param err LLVM error to consume.
/// @return Formatted error text.
std::string consume_llvm_error(llvm::Error err) {
  std::string msg;
  llvm::handleAllErrors(std::move(err), [&](const llvm::ErrorInfoBase& info) {
    if (!msg.empty())
      msg += "; ";
    msg += info.message();
  });
  return msg;
}

/// @brief Registers every `slang_rt_*` C ABI host symbol inside the ORC main JITDylib.
/// @param jit Target LLJIT instance.
/// @return Empty expected on success, or an LLVM error string.
std::expected<void, std::string> register_runtime_symbols(llvm::orc::LLJIT& jit) {
  llvm::orc::SymbolMap syms;
  for (const RuntimeFunction& function : runtime_functions()) {
    syms[jit.mangleAndIntern(function.name)] = {
        llvm::orc::ExecutorAddr::fromPtr(function.address),
        llvm::JITSymbolFlags::Exported,
    };
  }

  if (auto err = jit.getMainJITDylib().define(llvm::orc::absoluteSymbols(std::move(syms)))) {
    return std::unexpected(consume_llvm_error(std::move(err)));
  }
  return {};
}

} // namespace

/// @brief What the header keeps to itself, so that it needs no LLVM.
struct JitEngine::Impl {
  support::Logger* logger = nullptr;     ///< For the times of phases, or null.
  std::unique_ptr<llvm::orc::LLJIT> jit; ///< LLVM's engine.
};

JitEngine::JitEngine(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

JitEngine::~JitEngine() {
  // Coroutines run code that is about to be unmapped. When some do not stop in time, it stays: the
  // process ends soon.
  if (slang_rt_tasks_finish() == 0)
    (void)impl_.release();
}

std::expected<std::unique_ptr<JitEngine>, std::string> JitEngine::create(support::Logger* logger,
                                                                         bool traces) {
  init_native_jit_once();
  auto jit_or_err = llvm::orc::LLJITBuilder().create();
  if (!jit_or_err)
    return std::unexpected(consume_llvm_error(jit_or_err.takeError()));
  // Registered as for a debugger, the objects keep their symbols and line tables where the runtime
  // finds them when a trap prints its calls.
  if (traces) {
    if (auto err = llvm::orc::enableDebuggerSupport(**jit_or_err))
      return std::unexpected(consume_llvm_error(std::move(err)));
  }

  auto impl = std::make_unique<Impl>();
  impl->logger = logger;
  impl->jit = std::move(*jit_or_err);

  if (auto bound = register_runtime_symbols(*impl->jit); !bound)
    return std::unexpected(bound.error());

  return std::unique_ptr<JitEngine>(new JitEngine(std::move(impl)));
}

std::expected<void, std::string> JitEngine::add_module(std::unique_ptr<llvm::Module> module,
                                                       std::unique_ptr<llvm::LLVMContext> context) {
  support::ScopedPhaseTimer timer(impl_->logger, support::LogCategory::Codegen, "jit_add_module");
  module->setDataLayout(impl_->jit->getDataLayout());
  llvm::orc::ThreadSafeModule tsm(std::move(module), std::move(context));
  if (auto err = impl_->jit->addIRModule(std::move(tsm)))
    return std::unexpected(consume_llvm_error(std::move(err)));
  return {};
}

std::expected<void, std::string> JitEngine::add_object(const std::filesystem::path& object) {
  support::ScopedPhaseTimer timer(impl_->logger, support::LogCategory::Codegen, "jit_add_object");
  auto buffer = llvm::MemoryBuffer::getFile(object.string());
  if (!buffer)
    return std::unexpected(
        support::format("cannot read {}: {}", object.string(), buffer.getError().message()));
  if (auto err = impl_->jit->addObjectFile(std::move(*buffer)))
    return std::unexpected(consume_llvm_error(std::move(err)));
  return {};
}

std::expected<std::uintptr_t, std::string> JitEngine::lookup_address(std::string_view symbol_name) {
  auto sym = impl_->jit->lookup(llvm::StringRef(symbol_name.data(), symbol_name.size()));
  if (!sym)
    return std::unexpected(consume_llvm_error(sym.takeError()));
  return static_cast<std::uintptr_t>(sym->getValue());
}

std::expected<std::int64_t, std::string> JitEngine::run_i64(std::string_view symbol_name) {
  auto addr = lookup_address(symbol_name);
  if (!addr)
    return std::unexpected(addr.error());
  using FnPtr = std::int64_t (*)();
  // NOLINTNEXTLINE(performance-no-int-to-ptr): LLVM gives addresses as numbers
  auto fn = reinterpret_cast<FnPtr>(*addr);
  const std::int64_t result = fn();
  slang_rt_stdout_finish();
  return result;
}

std::expected<std::string, std::string> JitEngine::run_str(std::string_view symbol_name) {
  auto addr = lookup_address(symbol_name);
  if (!addr)
    return std::unexpected(addr.error());
  using FnPtr = void (*)(SlangString*);
  // NOLINTNEXTLINE(performance-no-int-to-ptr): LLVM gives addresses as numbers
  auto fn = reinterpret_cast<FnPtr>(*addr);
  SlangString text{};
  fn(&text);
  slang_rt_stdout_finish();
  std::string out(text.length > 0 ? text.data : "", text.length);
  slang_rt_mem_free(text.data);
  return out;
}

} // namespace slang::codegen
