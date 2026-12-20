/// @file
/// @brief Implementation of compile_unit() and parallel_for().

#include "unit_compiler.hpp"

#include <signal.h>

#include <algorithm>
#include <atomic>
#include <thread>
#include <mutex>
#include <vector>

#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/Signals.h>

#include "slang/codegen/llvm_context.hpp"
#include "slang/codegen/object_emitter.hpp"
#include "slang/codegen/thin_lto.hpp"
#include "slang/hir/module.hpp"

namespace slang::driver {

std::string compile_unit(const hir::HirModule& hir, const codegen::EmitOptions& opts,
                         const std::filesystem::path& object, const UnitTarget& target,
                         support::Logger* logger)
{
    codegen::LlvmBackendContext backend(logger);
    auto module = codegen::emit_llvm_ir(backend, hir, opts, logger);
    if (!module)
        return module.error();
    if (auto res = codegen::run_optimization_pipeline(**module, target.level, logger,
                                                      target.sanitizer, target.thin);
        !res)
        return res.error();
    auto res = target.thin ? codegen::write_thin_bitcode(**module, object)
                           : codegen::emit_object_file(**module, object, target.level,
                                                       logger);
    return res ? std::string() : res.error();
}

void prepare_threads()
{
    // LLVM installs its signal handlers, and a signal stack from malloc, on
    // the thread that first needs them. On the main thread that is harmless;
    // on a worker, whatever ends the thread (AddressSanitizer does) would
    // unmap memory it does not own. So the main thread asks first.
    static std::once_flag flag;
    std::call_once(flag, [] { llvm::sys::AddSignalHandler([](void*) {}, nullptr); });
}

void parallel_for(std::size_t count, const std::function<void(std::size_t)>& work)
{
    prepare_threads();
    std::atomic<std::size_t> next{0};
    const auto worker = [&] {
        // In case LLVM gave the thread a signal stack after all (see
        // prepare_threads()), it leaves with the stack it had.
        stack_t own{};
        const bool kept = ::sigaltstack(nullptr, &own) == 0;
        for (std::size_t i = next++; i < count; i = next++)
            work(i);
        if (kept)
            ::sigaltstack(&own, nullptr);
    };
    const std::size_t threads =
        std::min<std::size_t>(count, std::max(1U, std::thread::hardware_concurrency()));
    std::vector<std::jthread> pool;
    for (std::size_t t = 1; t < threads; ++t)
        pool.emplace_back(worker);
    worker();
}

} // namespace slang::driver
