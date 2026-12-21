/// @file
/// @brief The coroutine scheduler, tasks, and channels.

#ifndef SLANG_RUNTIME_RT_CORO_H
#define SLANG_RUNTIME_RT_CORO_H

#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Function signature executed by a spawned `Task` entry thunk.
typedef int64_t (*SlangTaskEntry)(void* env);

/// @brief Spawns a concurrent task onto the M:N work-stealing scheduler.
/// @param entry Task entry thunk returning a 64-bit result payload.
/// @param env Optional heap/arena environment passed to @p entry.
/// @return Owning SlangTask handle (`Task![T]`).
SlangTask* slang_rt_task_spawn(SlangTaskEntry entry, void* env);

/// @brief Blocks/awaits completion of @p task, consumes the handle, and returns its 64-bit result payload.
/// @param task Owning task handle (consumed by this call).
/// @return Task return value.
int64_t slang_rt_task_wait(SlangTask* task);

/// @brief Destroys one 64-bit payload word that owns memory or resources.
typedef void (*SlangWordDtor)(int64_t word);

/// @brief Registers how to destroy @p task's environment if it is cancelled before running.
/// @param task Active task handle owned by the caller.
/// @param dtor Destructor receiving the `env` passed to slang_rt_task_spawn().
/// @note An entry thunk that does run owns its environment and frees it itself.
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

/// @brief Blocks until no task is queued or running, detached ones included.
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

/// @brief Yields the current coroutine / worker thread during `select` polling.
void slang_rt_coro_yield(void);

/// @brief Closes @p ch so receivers observe end-of-stream after draining queued items.
/// @param ch Channel handle.
void slang_rt_chan_close(SlangChan* ch);

/// @brief Adds an owner to a shared channel handle (`NULL`-safe).
/// @param ch Channel handle; each retain needs a matching slang_rt_chan_drop().
void slang_rt_chan_retain(SlangChan* ch);

/// @brief Releases one owner of @p ch and frees it with the last one (`NULL`-safe).
/// @param ch Channel handle.
void slang_rt_chan_drop(SlangChan* ch);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_CORO_H
