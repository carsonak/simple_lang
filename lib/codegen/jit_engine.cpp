/// @file
/// @brief Implementation of LLVM 21 ORC `LLJIT` execution engine with bound `slang_rt` symbols.

#include "slang/codegen/jit_engine.hpp"

#include "slang/runtime/runtime_abi.h"
#include "slang/support/format.hpp"
#include "slang/support/logger.hpp"

#include <llvm/ExecutionEngine/Orc/Core.h>

#include <llvm/ExecutionEngine/Orc/Debugging/DebuggerSupport.h>
#include <llvm/ExecutionEngine/Orc/LLJIT.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/ExecutionEngine/Orc/ThreadSafeModule.h>
#include <llvm/IR/LLVMContext.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/Error.h>
#include <llvm/Support/TargetSelect.h>

#include <mutex>
#include <utility>

namespace slang::codegen {

namespace {

/// @brief Ensures LLVM native JIT target registries are initialized once per process.
void init_native_jit_once()
{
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
std::string consume_llvm_error(llvm::Error err)
{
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
// size: table of runtime C ABI symbols registered in the JIT
std::expected<void, std::string> register_runtime_symbols(llvm::orc::LLJIT& jit)
{
    llvm::orc::SymbolMap syms;
    auto bind = [&](const char* name, auto* fn_ptr) {
        syms[jit.mangleAndIntern(name)] = {
            llvm::orc::ExecutorAddr::fromPtr(reinterpret_cast<void*>(fn_ptr)),
            llvm::JITSymbolFlags::Exported,
        };
    };

    bind("slang_rt_panic", &slang_rt_panic);
    bind("slang_rt_stack_watch", &slang_rt_stack_watch);
    bind("slang_rt_stack_watch", &slang_rt_stack_watch);
    bind("slang_rt_trap_stale_ref", &slang_rt_trap_stale_ref);

    bind("slang_rt_fmt_str_repr", &slang_rt_fmt_str_repr);
    bind("slang_rt_fmt_char_repr", &slang_rt_fmt_char_repr);
    bind("slang_rt_fmt_ptr", &slang_rt_fmt_ptr);
    bind("slang_rt_fmt_pad", &slang_rt_fmt_pad);
    bind("slang_rt_string_grow", &slang_rt_string_grow);
    bind("slang_rt_print_begin", &slang_rt_print_begin);
    bind("slang_rt_print_end", &slang_rt_print_end);
    bind("slang_rt_stdout_flush", &slang_rt_stdout_flush);
    bind("slang_rt_fmt_i64", &slang_rt_fmt_i64);
    bind("slang_rt_fmt_u64", &slang_rt_fmt_u64);
    bind("slang_rt_fmt_f64", &slang_rt_fmt_f64);
    bind("slang_rt_fmt_any", &slang_rt_fmt_any);
    bind("slang_rt_fmt_bigint", &slang_rt_fmt_bigint);
    bind("slang_rt_fmt_bigrat", &slang_rt_fmt_bigrat);
    bind("slang_rt_fmt_bigfloat", &slang_rt_fmt_bigfloat);
    bind("slang_rt_fmt_panic", &slang_rt_fmt_panic);
    bind("slang_rt_shared_new", &slang_rt_shared_new);
    bind("slang_rt_shared_retain", &slang_rt_shared_retain);
    bind("slang_rt_shared_drop", &slang_rt_shared_drop);
    bind("slang_rt_any_retain", &slang_rt_any_retain);
    bind("slang_rt_any_drop", &slang_rt_any_drop);
    bind("slang_rt_object_size", &slang_rt_object_size);
    bind("slang_rt_object_drop", &slang_rt_object_drop);
    bind("slang_rt_object_relocate", &slang_rt_object_relocate);
    bind("slang_rt_set_args", &slang_rt_set_args);
    bind("slang_rt_args_count", &slang_rt_args_count);
    bind("slang_rt_arg_at", &slang_rt_arg_at);
    bind("slang_rt_cpu_has", &slang_rt_cpu_has);
    bind("slang_rt_test_directory", &slang_rt_test_directory);

    bind("slang_rt_bigint_from_i64", &slang_rt_bigint_from_i64);
    bind("slang_rt_bigint_from_str", &slang_rt_bigint_from_str);
    bind("slang_rt_bigint_clone", &slang_rt_bigint_clone);
    bind("slang_rt_bigrat_clone", &slang_rt_bigrat_clone);
    bind("slang_rt_bigfloat_clone", &slang_rt_bigfloat_clone);
    bind("slang_rt_bigint_drop", &slang_rt_bigint_drop);
    bind("slang_rt_bigint_add", &slang_rt_bigint_add);
    bind("slang_rt_bigint_sub", &slang_rt_bigint_sub);
    bind("slang_rt_bigint_mul", &slang_rt_bigint_mul);
    bind("slang_rt_bigint_div", &slang_rt_bigint_div);
    bind("slang_rt_bigint_mod", &slang_rt_bigint_mod);
    bind("slang_rt_bigint_pow", &slang_rt_bigint_pow);
    bind("slang_rt_bigint_and", &slang_rt_bigint_and);
    bind("slang_rt_bigint_or", &slang_rt_bigint_or);
    bind("slang_rt_bigint_xor", &slang_rt_bigint_xor);
    bind("slang_rt_bigint_shl", &slang_rt_bigint_shl);
    bind("slang_rt_bigint_shr", &slang_rt_bigint_shr);
    bind("slang_rt_bigint_not", &slang_rt_bigint_not);
    bind("slang_rt_bigint_neg", &slang_rt_bigint_neg);
    bind("slang_rt_bigint_cmp", &slang_rt_bigint_cmp);
    bind("slang_rt_bigint_to_i64", &slang_rt_bigint_to_i64);
    bind("slang_rt_bigint_from_words", &slang_rt_bigint_from_words);
    bind("slang_rt_bigint_to_words", &slang_rt_bigint_to_words);
    bind("slang_rt_bigint_from_f64", &slang_rt_bigint_from_f64);
    bind("slang_rt_bigint_to_f64", &slang_rt_bigint_to_f64);
    bind("slang_rt_bigrat_from_bigint", &slang_rt_bigrat_from_bigint);
    bind("slang_rt_bigrat_to_f64", &slang_rt_bigrat_to_f64);
    bind("slang_rt_bigfloat_to_f64", &slang_rt_bigfloat_to_f64);

    bind("slang_rt_bigrat_from_i64", &slang_rt_bigrat_from_i64);
    bind("slang_rt_bigrat_drop", &slang_rt_bigrat_drop);
    bind("slang_rt_bigrat_add", &slang_rt_bigrat_add);
    bind("slang_rt_bigrat_sub", &slang_rt_bigrat_sub);
    bind("slang_rt_bigrat_mul", &slang_rt_bigrat_mul);
    bind("slang_rt_bigrat_div", &slang_rt_bigrat_div);
    bind("slang_rt_bigrat_neg", &slang_rt_bigrat_neg);
    bind("slang_rt_bigrat_cmp", &slang_rt_bigrat_cmp);

    bind("slang_rt_bigfloat_from_i64", &slang_rt_bigfloat_from_i64);
    bind("slang_rt_bigfloat_from_f64", &slang_rt_bigfloat_from_f64);
    bind("slang_rt_bigfloat_from_bigint", &slang_rt_bigfloat_from_bigint);
    bind("slang_rt_bigfloat_drop", &slang_rt_bigfloat_drop);
    bind("slang_rt_bigfloat_add", &slang_rt_bigfloat_add);
    bind("slang_rt_bigfloat_sub", &slang_rt_bigfloat_sub);
    bind("slang_rt_bigfloat_mul", &slang_rt_bigfloat_mul);
    bind("slang_rt_bigfloat_div", &slang_rt_bigfloat_div);
    bind("slang_rt_bigfloat_neg", &slang_rt_bigfloat_neg);
    bind("slang_rt_bigfloat_sqrt", &slang_rt_bigfloat_sqrt);
    bind("slang_rt_bigrat_num", &slang_rt_bigrat_num);
    bind("slang_rt_bigrat_den", &slang_rt_bigrat_den);
    bind("slang_rt_bigint_bit_len", &slang_rt_bigint_bit_len);
    bind("slang_rt_bigfloat_cmp", &slang_rt_bigfloat_cmp);

    bind("slang_rt_region_new", &slang_rt_region_new);
    bind("slang_rt_region_with_cap", &slang_rt_region_with_cap);
    bind("slang_rt_region_alloc", &slang_rt_region_alloc);
    bind("slang_rt_region_gen", &slang_rt_region_gen);
    bind("slang_rt_check_gen", &slang_rt_check_gen);
    bind("slang_rt_region_drop", &slang_rt_region_drop);
    bind("slang_rt_region_free", &slang_rt_region_free);
    bind("slang_rt_region_realloc", &slang_rt_region_realloc);
    bind("slang_rt_region_reset", &slang_rt_region_reset);
    bind("slang_rt_region_defer_drop", &slang_rt_region_defer_drop);

    bind("slang_rt_coro_alloc", &slang_rt_coro_alloc);
    bind("slang_rt_coro_free", &slang_rt_coro_free);
    bind("slang_rt_coro_is_cancelled", &slang_rt_coro_is_cancelled);
    bind("slang_rt_coro_should_yield", &slang_rt_coro_should_yield);
    bind("slang_rt_coro_yield", &slang_rt_coro_yield);
    bind("slang_rt_coro_cleanup_enter", &slang_rt_coro_cleanup_enter);
    bind("slang_rt_coro_cleanup_leave", &slang_rt_coro_cleanup_leave);
    bind("slang_rt_coro_leave_cancelled", &slang_rt_coro_leave_cancelled);
    bind("slang_rt_coro_run_main", &slang_rt_coro_run_main);
    bind("slang_rt_exit_wait_set", &slang_rt_exit_wait_set);

    bind("slang_rt_task_new", &slang_rt_task_new);
    bind("slang_rt_task_result", &slang_rt_task_result);
    bind("slang_rt_task_start", &slang_rt_task_start);
    bind("slang_rt_task_is_done", &slang_rt_task_is_done);
    bind("slang_rt_task_request_cancel", &slang_rt_task_request_cancel);
    bind("slang_rt_task_detach", &slang_rt_task_detach);
    bind("slang_rt_task_done_within", &slang_rt_task_done_within);
    bind("slang_rt_task_done_within_start", &slang_rt_task_done_within_start);
    bind("slang_rt_task_done_within_finish", &slang_rt_task_done_within_finish);
    bind("slang_rt_task_wait", &slang_rt_task_wait);
    bind("slang_rt_task_wait_start", &slang_rt_task_wait_start);
    bind("slang_rt_task_wait_finish", &slang_rt_task_wait_finish);
    bind("slang_rt_task_drop", &slang_rt_task_drop);
    bind("slang_rt_task_drop_start", &slang_rt_task_drop_start);
    bind("slang_rt_task_drop_finish", &slang_rt_task_drop_finish);

    bind("slang_rt_chan_new", &slang_rt_chan_new);
    bind("slang_rt_chan_retain", &slang_rt_chan_retain);
    bind("slang_rt_chan_drop", &slang_rt_chan_drop);
    bind("slang_rt_chan_close", &slang_rt_chan_close);
    bind("slang_rt_chan_is_closed", &slang_rt_chan_is_closed);
    bind("slang_rt_chan_try_recv", &slang_rt_chan_try_recv);
    bind("slang_rt_chan_send", &slang_rt_chan_send);
    bind("slang_rt_chan_send_start", &slang_rt_chan_send_start);
    bind("slang_rt_chan_send_finish", &slang_rt_chan_send_finish);
    bind("slang_rt_chan_recv", &slang_rt_chan_recv);
    bind("slang_rt_chan_recv_start", &slang_rt_chan_recv_start);
    bind("slang_rt_chan_recv_finish", &slang_rt_chan_recv_finish);
    bind("slang_rt_select", &slang_rt_select);
    bind("slang_rt_select_start", &slang_rt_select_start);
    bind("slang_rt_select_finish", &slang_rt_select_finish);

    bind("slang_rt_profile_enable", &slang_rt_profile_enable);
    bind("slang_rt_profile_record_alloc", &slang_rt_profile_record_alloc);
    bind("slang_rt_profile_record_region_create",
         &slang_rt_profile_record_region_create);
    bind("slang_rt_profile_record_region_slab",
         &slang_rt_profile_record_region_slab);
    bind("slang_rt_profile_record_region_drop",
         &slang_rt_profile_record_region_drop);
    bind("slang_rt_profile_record_coro_spawn",
         &slang_rt_profile_record_coro_spawn);
    bind("slang_rt_profile_record_coro_yield",
         &slang_rt_profile_record_coro_yield);
    bind("slang_rt_profile_flush", &slang_rt_profile_flush);
    bind("slang_rt_trace_enter", &slang_rt_trace_enter);
    bind("slang_rt_trace_exit", &slang_rt_trace_exit);
    bind("slang_rt_trace_flush", &slang_rt_trace_flush);

    bind("slang_rt_os_open", &slang_rt_os_open);
    bind("slang_rt_os_close", &slang_rt_os_close);
    bind("slang_rt_os_error_kind", &slang_rt_os_error_kind);
    bind("slang_rt_os_read", &slang_rt_os_read);
    bind("slang_rt_os_write", &slang_rt_os_write);
    bind("slang_rt_os_pread", &slang_rt_os_pread);
    bind("slang_rt_os_pwrite", &slang_rt_os_pwrite);
    bind("slang_rt_os_lseek", &slang_rt_os_lseek);
    bind("slang_rt_os_ftruncate", &slang_rt_os_ftruncate);
    bind("slang_rt_os_rename", &slang_rt_os_rename);
    bind("slang_rt_os_unlink", &slang_rt_os_unlink);
    bind("slang_rt_os_mkdir", &slang_rt_os_mkdir);
    bind("slang_rt_os_rmdir", &slang_rt_os_rmdir);
    bind("slang_rt_os_chmod", &slang_rt_os_chmod);
    bind("slang_rt_os_fsync", &slang_rt_os_fsync);
    bind("slang_rt_os_fchmod", &slang_rt_os_fchmod);
    bind("slang_rt_os_stat", &slang_rt_os_stat);
    bind("slang_rt_os_fstat", &slang_rt_os_fstat);
    bind("slang_rt_os_getenv_buf", &slang_rt_os_getenv_buf);
    bind("slang_rt_os_getcwd", &slang_rt_os_getcwd);
    bind("slang_rt_os_getrandom", &slang_rt_os_getrandom);
    bind("slang_rt_os_map", &slang_rt_os_map);
    bind("slang_rt_os_unmap", &slang_rt_os_unmap);
    bind("slang_rt_os_clock_ns", &slang_rt_os_clock_ns);
    bind("slang_rt_time_sleep", &slang_rt_time_sleep);
    bind("slang_rt_time_sleep_start", &slang_rt_time_sleep_start);
    bind("slang_rt_time_sleep_finish", &slang_rt_time_sleep_finish);
    bind("slang_rt_os_wall_ns", &slang_rt_os_wall_ns);
    bind("slang_rt_os_cpu_time", &slang_rt_os_cpu_time);

    bind("slang_rt_mem_alloc", &slang_rt_mem_alloc);
    bind("slang_rt_mem_realloc", &slang_rt_mem_realloc);
    bind("slang_rt_mem_free", &slang_rt_mem_free);
    bind("slang_rt_mem_copy", &slang_rt_mem_copy);
    bind("slang_rt_mem_move", &slang_rt_mem_move);
    bind("slang_rt_mem_set", &slang_rt_mem_set);
    bind("slang_rt_mem_cmp", &slang_rt_mem_cmp);
    bind("slang_rt_bigint_from_decimal", &slang_rt_bigint_from_decimal);
    bind("slang_rt_bigint_to_decimal", &slang_rt_bigint_to_decimal);
    bind("slang_rt_parse_f64", &slang_rt_parse_f64);
    bind("slang_rt_format_f64", &slang_rt_format_f64);
    bind("slang_rt_utf8_prefix", &slang_rt_utf8_prefix);
    bind("slang_rt_text_cut", &slang_rt_text_cut);
    bind("slang_rt_hash_bytes", &slang_rt_hash_bytes);
    bind("slang_rt_hash_seed", &slang_rt_hash_seed);
    bind("slang_rt_str_cmp", &slang_rt_str_cmp);

    bind("slang_rt_os_socket", &slang_rt_os_socket);
    bind("slang_rt_os_bind_v4", &slang_rt_os_bind_v4);
    bind("slang_rt_os_listen", &slang_rt_os_listen);
    bind("slang_rt_os_accept", &slang_rt_os_accept);
    bind("slang_rt_os_connect_v4", &slang_rt_os_connect_v4);
    bind("slang_rt_os_sendto_v4", &slang_rt_os_sendto_v4);
    bind("slang_rt_os_recvfrom_v4", &slang_rt_os_recvfrom_v4);
    bind("slang_rt_os_setsockopt_int", &slang_rt_os_setsockopt_int);
    bind("slang_rt_os_getsockname_port_v4", &slang_rt_os_getsockname_port_v4);
    bind("slang_rt_io_adopt", &slang_rt_io_adopt);
    bind("slang_rt_io_pipe", &slang_rt_io_pipe);
    bind("slang_rt_io_close", &slang_rt_io_close);
    bind("slang_rt_io_try_read", &slang_rt_io_try_read);
    bind("slang_rt_io_try_write", &slang_rt_io_try_write);
    bind("slang_rt_io_wait", &slang_rt_io_wait);
    bind("slang_rt_io_wait_start", &slang_rt_io_wait_start);
    bind("slang_rt_io_wait_finish", &slang_rt_io_wait_finish);
    bind("slang_rt_process_start", &slang_rt_process_start);
    bind("slang_rt_process_try_wait", &slang_rt_process_try_wait);
    bind("slang_rt_process_end", &slang_rt_process_end);
    bind("slang_rt_process_id", &slang_rt_process_id);
    bind("slang_rt_process_exit", &slang_rt_process_exit);
    bind("slang_rt_process_watch_stops", &slang_rt_process_watch_stops);

    bind("slang_rt_mutex_new", &slang_rt_mutex_new);
    bind("slang_rt_mutex_lock", &slang_rt_mutex_lock);
    bind("slang_rt_mutex_lock_start", &slang_rt_mutex_lock_start);
    bind("slang_rt_mutex_lock_finish", &slang_rt_mutex_lock_finish);
    bind("slang_rt_mutex_try_lock", &slang_rt_mutex_try_lock);
    bind("slang_rt_mutex_unlock", &slang_rt_mutex_unlock);
    bind("slang_rt_mutex_drop", &slang_rt_mutex_drop);

    bind("slang_rt_rwlock_new", &slang_rt_rwlock_new);
    bind("slang_rt_rwlock_read", &slang_rt_rwlock_read);
    bind("slang_rt_rwlock_read_start", &slang_rt_rwlock_read_start);
    bind("slang_rt_rwlock_read_finish", &slang_rt_rwlock_read_finish);
    bind("slang_rt_rwlock_write", &slang_rt_rwlock_write);
    bind("slang_rt_rwlock_write_start", &slang_rt_rwlock_write_start);
    bind("slang_rt_rwlock_write_finish", &slang_rt_rwlock_write_finish);
    bind("slang_rt_rwlock_end_read", &slang_rt_rwlock_end_read);
    bind("slang_rt_rwlock_end_write", &slang_rt_rwlock_end_write);
    bind("slang_rt_rwlock_drop", &slang_rt_rwlock_drop);

    bind("slang_rt_sem_new", &slang_rt_sem_new);
    bind("slang_rt_sem_acquire", &slang_rt_sem_acquire);
    bind("slang_rt_sem_acquire_start", &slang_rt_sem_acquire_start);
    bind("slang_rt_sem_acquire_finish", &slang_rt_sem_acquire_finish);
    bind("slang_rt_sem_try_acquire", &slang_rt_sem_try_acquire);
    bind("slang_rt_sem_release", &slang_rt_sem_release);
    bind("slang_rt_sem_drop", &slang_rt_sem_drop);

    bind("slang_rt_wg_new", &slang_rt_wg_new);
    bind("slang_rt_wg_add", &slang_rt_wg_add);
    bind("slang_rt_wg_done", &slang_rt_wg_done);
    bind("slang_rt_wg_wait", &slang_rt_wg_wait);
    bind("slang_rt_wg_wait_start", &slang_rt_wg_wait_start);
    bind("slang_rt_wg_wait_finish", &slang_rt_wg_wait_finish);
    bind("slang_rt_wg_drop", &slang_rt_wg_drop);

    if (auto err = jit.getMainJITDylib().define(
            llvm::orc::absoluteSymbols(std::move(syms)))) {
        return std::unexpected(consume_llvm_error(std::move(err)));
    }
    return {};
}

} // namespace

/// @cond
struct JitEngine::Impl {
    support::Logger* logger = nullptr;
    std::unique_ptr<llvm::orc::LLJIT> jit;
};
/// @endcond

JitEngine::JitEngine(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
JitEngine::~JitEngine()
{
    // Coroutines run code that is about to be unmapped. When some do not stop in time,
    // it stays: the process ends soon.
    if (slang_rt_tasks_finish() == 0)
        (void)impl_.release();
}

std::expected<std::unique_ptr<JitEngine>, std::string>
JitEngine::create(support::Logger* logger, bool traces)
{
    init_native_jit_once();
    auto jit_or_err = llvm::orc::LLJITBuilder().create();
    if (!jit_or_err)
        return std::unexpected(consume_llvm_error(jit_or_err.takeError()));
    // Registered as for a debugger, the objects keep their symbols and line
    // tables where the runtime finds them when a trap prints its calls.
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

std::expected<void, std::string>
JitEngine::add_module(std::unique_ptr<llvm::Module> module,
                      std::unique_ptr<llvm::LLVMContext> context)
{
    support::ScopedPhaseTimer timer(impl_->logger, support::LogCategory::Codegen,
                                    "jit_add_module");
    module->setDataLayout(impl_->jit->getDataLayout());
    llvm::orc::ThreadSafeModule tsm(std::move(module), std::move(context));
    if (auto err = impl_->jit->addIRModule(std::move(tsm)))
        return std::unexpected(consume_llvm_error(std::move(err)));
    return {};
}

std::expected<void, std::string>
JitEngine::add_object(const std::filesystem::path& object)
{
    support::ScopedPhaseTimer timer(impl_->logger, support::LogCategory::Codegen,
                                    "jit_add_object");
    auto buffer = llvm::MemoryBuffer::getFile(object.string());
    if (!buffer)
        return std::unexpected(support::format("cannot read {}: {}", object.string(),
                                               buffer.getError().message()));
    if (auto err = impl_->jit->addObjectFile(std::move(*buffer)))
        return std::unexpected(consume_llvm_error(std::move(err)));
    return {};
}

std::expected<std::uintptr_t, std::string>
JitEngine::lookup_address(std::string_view symbol_name)
{
    auto sym = impl_->jit->lookup(
        llvm::StringRef(symbol_name.data(), symbol_name.size()));
    if (!sym)
        return std::unexpected(consume_llvm_error(sym.takeError()));
    return static_cast<std::uintptr_t>(sym->getValue());
}

std::expected<std::int64_t, std::string>
JitEngine::run_i64(std::string_view symbol_name)
{
    auto addr = lookup_address(symbol_name);
    if (!addr)
        return std::unexpected(addr.error());
    using FnPtr = std::int64_t (*)();
    auto fn = reinterpret_cast<FnPtr>(*addr);
    const std::int64_t result = fn();
    slang_rt_stdout_finish();
    return result;
}

std::expected<std::string, std::string>
JitEngine::run_str(std::string_view symbol_name)
{
    auto addr = lookup_address(symbol_name);
    if (!addr)
        return std::unexpected(addr.error());
    using FnPtr = void (*)(SlangString*);
    auto fn = reinterpret_cast<FnPtr>(*addr);
    SlangString text{};
    fn(&text);
    slang_rt_stdout_finish();
    std::string out(text.length > 0 ? text.data : "", text.length);
    slang_rt_mem_free(text.data);
    return out;
}

} // namespace slang::codegen
