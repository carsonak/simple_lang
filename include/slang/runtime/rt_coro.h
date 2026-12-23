/// @file
/// @brief What compiled code calls to run coroutines, tasks, channels and `select`.
///
/// **Operations that may wait** come as three functions. For an operation `NAME`:
///
/// - `T NAME(arguments)` blocks the calling thread. Plain functions call it.
/// - `int32_t NAME_start(storage, task, arguments)` begins it in a coroutine. `storage` is
///   `SLANG_WAIT_OPERATION_BYTES` of the frame. 1 means: stop, and go on with the next function
///   when resumed. 0 means: go on with it at once.
/// - `int32_t NAME_finish(storage, T* result)` ends it. 1 means that the coroutine was cancelled:
///   `result` is not set, and it has to leave. `result` may be null.
///
/// SLANG_WAIT_OPERATION declares all three. The places that compiled code reads and writes itself
/// are in `coroutine_layout.h`.
#ifndef SLANG_RUNTIME_RT_CORO_H
#define SLANG_RUNTIME_RT_CORO_H

#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// Head of a coroutine's frame.
typedef struct SlangFrame SlangFrame;

/// Destroys a value in place.
typedef void (*SlangValueDtor)(void* value);

/// Declares the three functions of an operation, see the head of this file.
#define SLANG_WAIT_OPERATION(result, name, ...)                                                    \
  result name(__VA_ARGS__);                                                                        \
  int32_t name##_start(void* storage, SlangTask* task, __VA_ARGS__);                               \
  int32_t name##_finish(void* storage, void* out)

/// @name Frames
/// @{

/// @brief Memory for a frame.
/// @param size Bytes.
/// @param align Power of two that the address has to be a multiple of.
/// @return Block, never null, aligned to @p align and at least as any block of `malloc`.
void* slang_rt_coro_alloc(uint64_t size, uint64_t align);
/// @brief Frees a frame.
/// @param ptr Block of slang_rt_coro_alloc().
/// @param size The size it was asked for with.
void slang_rt_coro_free(void* ptr, uint64_t size);
/// @brief Whether the function has to leave because its task was cancelled.
/// @param frame Frame of the running function.
/// @return 0 or 1; always 0 in destructors.
int32_t slang_rt_coro_is_cancelled(const SlangFrame* frame);
/// @brief Whether a loop should yield now, or was cancelled.
/// @param frame Frame of the running function.
/// @return 0 or 1.
int32_t slang_rt_coro_should_yield(const SlangFrame* frame);
/// @brief Lets other threads run. For a plain function; coroutines stop instead.
void slang_rt_coro_yield(void);
/// @brief Begins destructors, which run to their end even in a cancelled task.
/// @param frame Frame of the running function.
void slang_rt_coro_cleanup_enter(SlangFrame* frame);
/// @brief Ends what slang_rt_coro_cleanup_enter() began.
/// @param frame The same frame.
void slang_rt_coro_cleanup_leave(SlangFrame* frame);
/// @brief Tells the caller, or whoever waits for the task, that there is no result.
/// @param frame Frame of a function that leaves because of a cancel.
void slang_rt_coro_leave_cancelled(SlangFrame* frame);
/// @brief Runs `main` until it has ended.
///
/// Does not return when `main` has ended on another thread and the calling one is stuck in a
/// coroutine that does not stop: the process then ends as after slang_rt_tasks_finish().
/// @param frame Its frame, not begun yet.
/// @param status_of Makes the exit status out of the result and destroys the result. Called once,
///        on any thread.
/// @param result Where the frame puts the result; may be null.
/// @return The status.
int64_t slang_rt_coro_run_main(SlangFrame* frame, int64_t (*status_of)(void* result), void* result);
/// @brief Cancels the coroutines that still run after `main` has returned, and waits for their
///        destructors, but not forever.
///
/// Whoever takes long is reported on standard error. The environment sets the times and how much is
/// told: `SLANG_EXIT_TIMEOUT_MS`, `SLANG_EXIT_REPORT_MS`, `SLANG_EXIT_DETAIL`.
/// @return 0 when some did not stop in time. They still run, so the process has to end with
///         slang_rt_process_exit(), without destroying anything.
int32_t slang_rt_tasks_finish(void);

/// @name What slang_rt_tasks_finish() tells about coroutines that take long
/// @{
#define SLANG_EXIT_DETAIL_COUNT 0 ///< how many there are
#define SLANG_EXIT_DETAIL_LIST 1  ///< and where each was started, and what it waits for
#define SLANG_EXIT_DETAIL_CALLS 2 ///< and the calls that each is in
/// @}

/// @brief Sets how slang_rt_tasks_finish() waits; the environment wins over it.
/// @param longest_ns How long, from the end of `main` on; INT64_MAX for no limit.
/// @param report_after_ns When to report; at the end of the wait if that is earlier.
/// @param detail SLANG_EXIT_DETAIL_*.
void slang_rt_exit_wait_set(int64_t longest_ns, int64_t report_after_ns, int32_t detail);

/// @}
/// @name Tasks
/// @{

/// @brief Makes a task for a call that is about to be made.
/// @param result_size Bytes of its result.
/// @param result_align Alignment that the result needs, a power of two.
/// @param dtor Destroys a result that nobody takes, or null.
/// @return The handle.
SlangTask* slang_rt_task_new(uint64_t result_size, uint64_t result_align, SlangValueDtor dtor);
/// @brief Where the first function of a task puts its result.
/// @param task The task.
/// @return Address, aligned as asked for.
void* slang_rt_task_result(SlangTask* task);
/// @brief Lets a new task run.
/// @param task Task of slang_rt_task_new().
/// @param frame Frame of its first function, not begun yet.
void slang_rt_task_start(SlangTask* task, SlangFrame* frame);
/// @brief Whether a task is done.
/// @param task The task.
/// @return 0 or 1.
int32_t slang_rt_task_is_done(const SlangTask* task);
/// @brief Asks a task to stop, and does not wait until it has.
/// @param task The task. The handle stays.
void slang_rt_task_request_cancel(SlangTask* task);
/// @brief Lets a task run on without its handle.
/// @param task The handle; it is gone afterwards.
void slang_rt_task_detach(SlangTask* task);
/// @brief Waits for a task and takes its result.
/// @param target The task's handle; it is gone afterwards, unless the wait itself was cancelled.
/// @param result Where the result goes.
/// @return 1, or 0 when the task was cancelled and has no result.
SLANG_WAIT_OPERATION(int32_t, slang_rt_task_wait, SlangTask* target, void* result);
/// @brief Waits until a task is done, but not for longer than a certain time.
/// @param target The task's handle, which stays.
/// @param duration_ns Longest wait in nanoseconds.
/// @return 1 when the task is done, or 0.
SLANG_WAIT_OPERATION(int32_t, slang_rt_task_done_within, SlangTask* target, int64_t duration_ns);
/// @brief Cancels a task, waits for its destructors and frees it.
/// @param target The task's handle.
SLANG_WAIT_OPERATION(void, slang_rt_task_drop, SlangTask* target);

/// @}
/// @name Channels
/// @{

/// @brief Makes a channel.
/// @param capacity Values it holds; 0 for handing over directly. Negative traps.
/// @param value_size Bytes of a value, a multiple of its alignment.
/// @param value_align Alignment that a value needs, a power of two.
/// @param dtor Destroys a value that nobody receives, or null.
/// @return Channel with one reference.
SlangChan* slang_rt_chan_new(int64_t capacity, uint64_t value_size, uint64_t value_align,
                             SlangValueDtor dtor);
/// @brief Adds a reference.
/// @param ch Channel.
void slang_rt_chan_retain(SlangChan* ch);
/// @brief Gives a reference back.
/// @param ch Channel, or null.
void slang_rt_chan_drop(SlangChan* ch);
/// @brief Ends a channel. What it holds can still be received.
/// @param ch Channel.
void slang_rt_chan_close(SlangChan* ch);
/// @brief Whether a channel was closed.
/// @param ch Channel.
/// @return 0 or 1.
int32_t slang_rt_chan_is_closed(SlangChan* ch);
/// @brief Moves a value out of a channel if one is there now.
/// @param ch Channel.
/// @param value Where it goes; unchanged when there is none.
/// @return 1 with a value; 0 when it is empty, closed or not.
int32_t slang_rt_chan_try_recv(SlangChan* ch, void* value);
/// @brief Moves a value into a channel. Traps when it is closed.
/// @param ch Channel.
/// @param value Where the value is.
SLANG_WAIT_OPERATION(void, slang_rt_chan_send, SlangChan* ch, void* value);
/// @brief Moves a value out of a channel.
/// @param ch Channel.
/// @param value Where it goes.
/// @return 1 with a value; 0 when the channel is closed and empty.
SLANG_WAIT_OPERATION(int32_t, slang_rt_chan_recv, SlangChan* ch, void* value);
/// @brief Waits for the first of several arms.
/// @param arms The arms; `coroutine_layout.h` describes one.
/// @param count How many.
/// @param has_default 1 to wait for none when no arm can go on now.
/// @return Number of the arm, or -1 for the default.
SLANG_WAIT_OPERATION(int32_t, slang_rt_select, void* arms, uint32_t count, int32_t has_default);

/// @}
/// @name Time
/// @{

/// @brief Goes on after a time.
/// @param duration_ns Nanoseconds; at once when it is not above 0.
SLANG_WAIT_OPERATION(void, slang_rt_time_sleep, int64_t duration_ns);

/// @}

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_CORO_H
