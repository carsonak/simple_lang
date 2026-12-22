/// @file
/// @brief Stackless coroutine runtime, M:N work-stealing scheduler, tasks, and channels.

#ifndef SLANG_RUNTIME_RT_CORO_H
#define SLANG_RUNTIME_RT_CORO_H

#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Function signature executed by a legacy spawned `Task` entry thunk.
typedef int64_t (*SlangTaskEntry)(void* env);

/// @brief Destroys one 64-bit payload word that owns memory or resources.
typedef void (*SlangWordDtor)(int64_t word);

/// @brief Allocates a coroutine frame block of @p size bytes (from per-worker free list when enabled).
/// @param size Byte size requested by `llvm.coro.size`.
/// @return Non-null pointer to allocated frame memory.
void* slang_rt_coro_alloc(size_t size);

/// @brief Frees a coroutine frame block of @p size bytes (NULL-safe).
/// @param ptr Pointer returned by `llvm.coro.free`, or `NULL` if elided.
/// @param size Byte size originally requested.
void slang_rt_coro_free(void* ptr, size_t size);

/// @brief Initializes an embedded `SlangCoroFrame` header inside an LLVM coroutine frame.
/// @param frame Pointer to the 88-byte promise header (`SlangCoroFrame`).
/// @param hdl Coroutine handle returned by `llvm.coro.begin`.
/// @param frame_size Allocated frame size in bytes.
/// @param fn_name Optional static C-string name of the coroutine function for diagnostics.
void slang_rt_coro_init_frame(void* frame, void* hdl, uint32_t frame_size,
                              const char* fn_name);

/// @brief Submits an initialized coroutine frame as a root `Task![T]` onto the scheduler.
/// @param frame Initialized `SlangCoroFrame*` returned by a `$coro` ramp.
/// @return Owning `SlangTask*` handle (aliasing @p frame).
SlangTask* slang_rt_coro_spawn_frame(void* frame);

/// @brief Runs the program's `main` coroutine on the calling thread as Worker 0 until completion.
/// @param frame Initialized `SlangCoroFrame*` for `main$coro`.
void slang_rt_coro_run_main(void* frame);

/// @brief Stops and joins all scheduler worker and monitor threads, resetting state for re-entrant JIT runs.
void slang_rt_coro_shutdown(void);

/// @brief Marks @p frame to yield cooperatively at its next `llvm.coro.suspend`.
/// @param frame Active coroutine frame header.
void slang_rt_coro_prep_yield(void* frame);

/// @brief Links @p child as a direct suspending callee of @p frame for trampoline dispatch.
/// @param frame Calling coroutine frame header.
/// @param child Newly created child coroutine frame header.
void slang_rt_coro_prep_call(void* frame, void* child);

/// @brief Checks whether @p task is done, or arms @p frame to suspend waiting on @p task.
/// @param frame Calling coroutine frame header.
/// @param task Task handle being awaited.
/// @return `1` if @p task is already complete (skip suspend), `0` if caller must suspend.
int32_t slang_rt_coro_prep_wait(void* frame, SlangTask* task);

/// @brief Requests cooperative cancellation of @p task and arms @p frame to await cleanup.
/// @param frame Calling coroutine frame header.
/// @param task Task handle being cancelled or dropped.
/// @return `1` if @p task is already complete (skip suspend), `0` if caller must suspend.
int32_t slang_rt_coro_prep_cancel(void* frame, SlangTask* task);

/// @brief Extracts @p task's result word after completion and releases the handle reference.
/// @param task Completed task handle (consumed).
/// @param take_result Non-zero if ownership of the result word is transferred to the caller.
/// @param out_has_result Optional pointer set to `1` if a result was produced, `0` if cancelled.
/// @return Result word (or `0` when cancelled).
int64_t slang_rt_coro_finish_wait(SlangTask* task, int32_t take_result,
                                  int32_t* out_has_result);

/// @brief Releases @p task's handle reference after cooperative cancellation completes.
/// @param task Cancelled and completed task handle (consumed).
void slang_rt_coro_finish_cancel(SlangTask* task);

/// @brief Checks whether @p frame should cooperatively unwind due to cancellation.
/// @param frame Active coroutine frame header.
/// @return `1` if cancelled and not inside a destructor, `0` otherwise.
int32_t slang_rt_coro_is_cancelled(const void* frame);

/// @brief Enters an un-cancellable destructor scope inside @p frame.
/// @param frame Active coroutine frame header.
void slang_rt_coro_drop_enter(void* frame);

/// @brief Leaves an un-cancellable destructor scope inside @p frame.
/// @param frame Active coroutine frame header.
void slang_rt_coro_drop_exit(void* frame);

/// @brief Stores the encoded return word on @p frame at normal completion.
/// @param frame Active coroutine frame header.
/// @param word Encoded 64-bit return value.
/// @param has_result Non-zero for normal completion, `0` for cancelled unwind.
void slang_rt_coro_mark_result(void* frame, int64_t word, int32_t has_result);

/// @brief Checks whether a running loop in @p frame should yield (preempted, cancelled, seeded, or no-monitor quantum).
/// @param frame Active coroutine frame header (may be `NULL`).
/// @return `1` if the coroutine should suspend and yield, `0` to continue.
int32_t slang_rt_coro_should_yield(const void* frame);

/// @brief Returns a pointer to the current worker's atomic preemption flag byte (never NULL).
/// @return Pointer to a `uint8_t` flag read relaxed in outlined loop helpers.
const uint8_t* slang_rt_coro_preempt_flag(void);

/// @brief Hands off the current worker's run queue before a potentially blocking OS call.
void slang_rt_coro_enter_blocking(void);

/// @brief Re-acquires a worker slot after a blocking OS call completes.
void slang_rt_coro_exit_blocking(void);

/// @brief Spawns a legacy thunk task onto the M:N work-stealing scheduler.
/// @param entry Task entry thunk returning a 64-bit result payload.
/// @param env Optional heap/arena environment passed to @p entry.
/// @return Owning SlangTask handle (`Task![T]`).
SlangTask* slang_rt_task_spawn(SlangTaskEntry entry, void* env);

/// @brief Blocks/awaits completion of @p task, consumes the handle, and returns its 64-bit result payload.
/// @param task Owning task handle (consumed by this call).
/// @return Task return value.
int64_t slang_rt_task_wait(SlangTask* task);

/// @brief Registers how to destroy @p task's environment if it is cancelled before running.
/// @param task Active task handle owned by the caller.
/// @param dtor Destructor receiving the `env` passed to slang_rt_task_spawn().
void slang_rt_task_set_env_dtor(SlangTask* task, void (*dtor)(void* env));

/// @brief Registers how to destroy a task result that is never claimed.
/// @param task Active task handle owned by the caller.
/// @param dtor Destructor for the result word.
void slang_rt_task_set_result_dtor(SlangTask* task, SlangWordDtor dtor);

/// @brief Awaits @p task, consumes the handle, and transfers ownership of its result word to the caller.
/// @param task Owning task handle (consumed by this call).
/// @return Result word, or `0` when the task was cancelled before running.
int64_t slang_rt_task_take(SlangTask* task);

/// @brief Polls whether @p task has completed without blocking.
/// @param task Active task handle.
/// @return `1` if completed, `0` otherwise.
int32_t slang_rt_task_is_done(const SlangTask* task);

/// @brief Requests cooperative cancellation of @p task, awaits cleanup, and consumes the handle.
/// @param task Owning task handle (consumed by this call).
void slang_rt_task_cancel(SlangTask* task);

/// @brief Detaches @p task and consumes the handle so it runs independently until completion.
/// @param task Owning task handle (consumed by this call).
void slang_rt_task_detach(SlangTask* task);

/// @brief Drops a `Task![T]` handle (implements cancel-on-drop if un-waited and un-detached).
/// @param task Task handle (`NULL`-safe).
void slang_rt_task_drop(SlangTask* task);

/// @brief Blocks until no detached task is queued or running.
/// @note The JIT calls this before it frees the code those tasks run.
void slang_rt_tasks_finish(void);

/// @brief Creates a new bounded/unbounded typed MPMC channel carrying 64-bit words/pointers.
/// @param cap Ring capacity (`0` = unbounded queue).
/// @return Owning SlangChan handle.
SlangChan* slang_rt_chan_new(size_t cap);

/// @brief Registers how to destroy values still queued when @p ch is dropped.
/// @param ch Channel handle.
/// @param dtor Destructor for each queued word.
void slang_rt_chan_set_elem_dtor(SlangChan* ch, SlangWordDtor dtor);

/// @brief Sends @p value into @p ch, blocking if bounded and full.
/// @param ch Active channel handle.
/// @param value 64-bit payload or pointer.
void slang_rt_chan_send(SlangChan* ch, int64_t value);

/// @brief Receives the next value from @p ch; sets `*ok = 1` on value or `*ok = 0` when closed and empty.
/// @param ch Active channel handle.
/// @param ok Optional status output pointer.
/// @return Received 64-bit payload (`0` if closed).
int64_t slang_rt_chan_recv(SlangChan* ch, int32_t* ok);

/// @brief Non-blocking receive from @p ch for `select` polling.
/// @param ch Channel handle.
/// @param out_val Output pointer receiving 64-bit payload (`0` if closed).
/// @param out_ok Output status pointer (`1` = received, `0` = closed & empty).
/// @return `1` if ready (received or closed), `0` if open and empty.
int32_t slang_rt_chan_try_recv(SlangChan* ch, int64_t* out_val, int32_t* out_ok);

/// @brief Non-blocking send into @p ch for `select` polling.
/// @param ch Channel handle.
/// @param value 64-bit payload or pointer.
/// @return `1` if sent, `0` if bounded and full.
int32_t slang_rt_chan_try_send(SlangChan* ch, int64_t value);

/// @brief Yields the current worker thread during polling outside a stackless coroutine.
void slang_rt_coro_yield(void);

/// @brief Closes @p ch so receivers observe end-of-stream after draining queued items.
/// @param ch Channel handle.
void slang_rt_chan_close(SlangChan* ch);

/// @brief Adds an owner to a shared channel handle (`NULL`-safe).
/// @param ch Channel handle; each retain needs a matching slang_rt_chan_drop().
void slang_rt_chan_retain(SlangChan* ch);

/// @brief Releases one owner of @p ch and frees it with the last one (`NULL`-safe).
/// @param ch Channel handle (`NULL`-safe).
void slang_rt_chan_drop(SlangChan* ch);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_CORO_H
