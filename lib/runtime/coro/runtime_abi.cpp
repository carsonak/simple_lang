/// @file
/// @brief The functions of `rt_coro.h` and `rt_sync.h` that compiled code calls.
///
/// Only translation: from the names and plain pointers of compiled code to the classes of the
/// runtime. What a function does is documented in those headers.

#include "channel.hpp"
#include "coroutine_abi.hpp"
#include "coroutine_memory.hpp"
#include "mutex.hpp"
#include "program.hpp"
#include "rw_lock.hpp"
#include "select.hpp"
#include "semaphore.hpp"
#include "sleep.hpp"
#include "sync_layer.hpp"
#include "task.hpp"
#include "task_join.hpp"
#include "turn_hooks.hpp"
#include "wait_group.hpp"
#include "worker.hpp"

#include "slang/runtime/rt_coro.h"
#include "slang/runtime/rt_panic.h"
#include "slang/runtime/rt_sync.h"

#include <cstdint>

namespace {

using namespace slang::rt;

/// @brief The runtime's class behind an opaque pointer of compiled code.
template <class Pointer> struct ClassOf;

// Rows of a table that the template above describes.
/// @cond
template <> struct ClassOf<SlangTask*> {
  using Type = Task*;
};

template <> struct ClassOf<const SlangTask*> {
  using Type = const Task*;
};

template <> struct ClassOf<SlangFrame*> {
  using Type = FrameHeader*;
};

template <> struct ClassOf<const SlangFrame*> {
  using Type = const FrameHeader*;
};

template <> struct ClassOf<SlangChan*> {
  using Type = Channel*;
};

template <> struct ClassOf<SlangMutex*> {
  using Type = Mutex*;
};

template <> struct ClassOf<SlangRwLock*> {
  using Type = RwLock*;
};

template <> struct ClassOf<SlangSemaphore*> {
  using Type = Semaphore*;
};

template <> struct ClassOf<SlangWaitGroup*> {
  using Type = WaitGroup*;
};

/// @endcond

template <class Pointer> auto unwrap(Pointer* pointer) {
  if constexpr (requires { typename ClassOf<Pointer*>::Type; })
    return reinterpret_cast<typename ClassOf<Pointer*>::Type>(pointer);
  else
    return pointer;
}

template <class Number>
  requires(!std::is_pointer_v<Number>)
Number unwrap(Number number) {
  return number;
}

} // namespace

// Documented in rt_coro.h and rt_sync.h.
/// @cond
extern "C" {

// ---- Frames ----

void* slang_rt_coro_alloc(uint64_t size, uint64_t align) {
  return allocate_block(size, align);
}

void slang_rt_coro_free(void* ptr, uint64_t size) {
  free_block(ptr, size);
}

int32_t slang_rt_coro_is_cancelled(const SlangFrame* frame) {
  const Task& task = *unwrap(frame)->task;
  return task.cancel_requested() && task.private_.cleanup_depth == 0 ? 1 : 0;
}

int32_t slang_rt_coro_should_yield(const SlangFrame* frame) {
  return Worker::current()->should_yield() || slang_rt_coro_is_cancelled(frame) != 0 ? 1 : 0;
}

void slang_rt_coro_yield(void) {
  on_task_yields();
  sync::give_way();
}

void slang_rt_coro_cleanup_enter(SlangFrame* frame) {
  ++unwrap(frame)->task->private_.cleanup_depth;
}

void slang_rt_coro_cleanup_leave(SlangFrame* frame) {
  --unwrap(frame)->task->private_.cleanup_depth;
}

void slang_rt_coro_leave_cancelled(SlangFrame* frame) {
  FrameHeader& header = *unwrap(frame);
  if (header.caller != nullptr)
    header.caller->callee_was_cancelled = 1;
  else
    header.task->private_.has_result = false;
}

int64_t slang_rt_coro_run_main(SlangFrame* frame, int64_t (*status_of)(void* result),
                               void* result) {
  return run_main_task(*unwrap(frame), status_of, result);
}

int32_t slang_rt_tasks_finish(void) {
  return end_program() ? 1 : 0;
}

void slang_rt_exit_wait_set(int64_t longest_ns, int64_t report_after_ns, int32_t detail) {
  set_exit_wait(ExitWait{.longest_ns = longest_ns,
                         .report_after_ns = report_after_ns,
                         .detail = static_cast<ExitDetail>(detail)});
}

// ---- Tasks ----

SlangTask* slang_rt_task_new(uint64_t result_size, uint64_t result_align, SlangValueDtor dtor) {
  Task& task = new_task(result_size, result_align, dtor);
  // One before the return address lies inside the call, so it has the line of `cor`.
  task.private_.started_at = reinterpret_cast<std::uintptr_t>(__builtin_return_address(0));
  return reinterpret_cast<SlangTask*>(&task);
}

void* slang_rt_task_result(SlangTask* task) {
  return unwrap(task)->result();
}

void slang_rt_task_start(SlangTask* task, SlangFrame* frame) {
  on_task_started();
  Task& started = *unwrap(task);
  Scheduler& scheduler = program_scheduler();
  started.set_first_function(*unwrap(frame), scheduler.settings().limits.stack_bytes);
  scheduler.submit(started, Placement::Next);
}

int32_t slang_rt_task_is_done(const SlangTask* task) {
  return unwrap(task)->is_done() ? 1 : 0;
}

void slang_rt_task_request_cancel(SlangTask* task) {
  unwrap(task)->request_cancel();
}

void slang_rt_task_detach(SlangTask* task) {
  unwrap(task)->detach();
}

int32_t slang_rt_task_wait(SlangTask* target, void* result) {
  return run_in_thread<JoinOperation, int32_t>(unwrap(target), result);
}
SLANG_DEFINE_IN_COROUTINE(slang_rt_task_wait, JoinOperation, int32_t,
                          (SlangTask * target, void* result), unwrap(target), result)

int32_t slang_rt_task_done_within(SlangTask* target, int64_t duration_ns) {
  return done_within_in_thread(*unwrap(target), duration_ns) ? 1 : 0;
}
SLANG_DEFINE_IN_COROUTINE(slang_rt_task_done_within, DoneWithinOperation, int32_t,
                          (SlangTask * target, int64_t duration_ns), unwrap(target), duration_ns)

void slang_rt_task_drop(SlangTask* target) {
  run_in_thread<DropOperation, Nothing>(unwrap(target));
}
SLANG_DEFINE_IN_COROUTINE(slang_rt_task_drop, DropOperation, Nothing, (SlangTask * target),
                          unwrap(target))

// ---- Channels ----

SlangChan* slang_rt_chan_new(int64_t capacity, uint64_t value_size, uint64_t value_align,
                             SlangValueDtor dtor) {
  if (capacity < 0)
    slang_rt_panic("RT0025", "the capacity of a channel is below 0");
  return reinterpret_cast<SlangChan*>(
      &Channel::make(static_cast<std::size_t>(capacity), value_size, value_align, dtor));
}

void slang_rt_chan_retain(SlangChan* ch) {
  unwrap(ch)->add_reference();
}

void slang_rt_chan_drop(SlangChan* ch) {
  if (ch != nullptr)
    unwrap(ch)->drop_reference();
}

void slang_rt_chan_close(SlangChan* ch) {
  unwrap(ch)->close();
}

int32_t slang_rt_chan_is_closed(SlangChan* ch) {
  return unwrap(ch)->is_closed() ? 1 : 0;
}

int32_t slang_rt_chan_try_recv(SlangChan* ch, void* value) {
  return unwrap(ch)->receive_now(value) ? 1 : 0;
}

void slang_rt_chan_send(SlangChan* ch, void* value) {
  run_in_thread<SendOperation, Nothing>(unwrap(ch), value);
}
SLANG_DEFINE_IN_COROUTINE(slang_rt_chan_send, SendOperation, Nothing, (SlangChan * ch, void* value),
                          unwrap(ch), value)

int32_t slang_rt_chan_recv(SlangChan* ch, void* value) {
  return run_in_thread<ReceiveOperation, int32_t>(unwrap(ch), value);
}
SLANG_DEFINE_IN_COROUTINE(slang_rt_chan_recv, ReceiveOperation, int32_t,
                          (SlangChan * ch, void* value), unwrap(ch), value)

int32_t slang_rt_select(void* arms, uint32_t count, int32_t has_default) {
  return run_in_thread<SelectOperation, int32_t>(static_cast<SelectArm*>(arms), count, has_default);
}
SLANG_DEFINE_IN_COROUTINE(slang_rt_select, SelectOperation, int32_t,
                          (void* arms, uint32_t count, int32_t has_default),
                          static_cast<SelectArm*>(arms), count, has_default)

// ---- Time ----

void slang_rt_time_sleep(int64_t duration_ns) {
  sleep_in_thread(duration_ns);
}
SLANG_DEFINE_IN_COROUTINE(slang_rt_time_sleep, SleepOperation, Nothing, (int64_t duration_ns),
                          duration_ns)

// ---- Locks ----

SlangMutex* slang_rt_mutex_new(void) {
  return reinterpret_cast<SlangMutex*>(new Mutex);
}

int64_t slang_rt_mutex_lock(SlangMutex* m, int64_t waits_since) {
  return run_in_thread<LockOperation, int64_t>(unwrap(m), waits_since);
}
SLANG_DEFINE_IN_COROUTINE(slang_rt_mutex_lock, LockOperation, int64_t,
                          (SlangMutex * m, int64_t waits_since), unwrap(m), waits_since)

int32_t slang_rt_mutex_try_lock(SlangMutex* m) {
  return unwrap(m)->try_acquire() ? 1 : 0;
}

int32_t slang_rt_mutex_try_lock_fast(SlangMutex* m) {
  return unwrap(m)->try_acquire_fast() ? 1 : 0;
}

void slang_rt_mutex_unlock(SlangMutex* m) {
  unwrap(m)->release();
}

void slang_rt_mutex_drop(SlangMutex* m) {
  if constexpr (kChecksLockOrder)
    program_lock_order().forget(unwrap(m));
  delete unwrap(m);
}

SlangRwLock* slang_rt_rwlock_new(void) {
  return reinterpret_cast<SlangRwLock*>(new RwLock);
}

void slang_rt_rwlock_read(SlangRwLock* l) {
  run_in_thread<RwLockOperation<Access::Read>, Nothing>(unwrap(l));
}
SLANG_DEFINE_IN_COROUTINE(slang_rt_rwlock_read, RwLockOperation<Access::Read>, Nothing,
                          (SlangRwLock * l), unwrap(l))

int32_t slang_rt_rwlock_try_read_fast(SlangRwLock* l) {
  return unwrap(l)->try_acquire_fast(Access::Read) ? 1 : 0;
}

int64_t slang_rt_rwlock_write(SlangRwLock* l, int64_t waits_since) {
  return run_in_thread<RwLockOperation<Access::Write>, int64_t>(unwrap(l), waits_since);
}
SLANG_DEFINE_IN_COROUTINE(slang_rt_rwlock_write, RwLockOperation<Access::Write>, int64_t,
                          (SlangRwLock * l, int64_t waits_since), unwrap(l), waits_since)

int32_t slang_rt_rwlock_try_write_fast(SlangRwLock* l) {
  return unwrap(l)->try_acquire_fast(Access::Write) ? 1 : 0;
}

void slang_rt_rwlock_end_read(SlangRwLock* l) {
  unwrap(l)->release(Access::Read);
}

void slang_rt_rwlock_end_write(SlangRwLock* l) {
  unwrap(l)->release(Access::Write);
}

void slang_rt_rwlock_drop(SlangRwLock* l) {
  if constexpr (kChecksLockOrder)
    program_lock_order().forget(unwrap(l));
  delete unwrap(l);
}

SlangSemaphore* slang_rt_sem_new(int64_t permits) {
  return reinterpret_cast<SlangSemaphore*>(new Semaphore(permits));
}

int64_t slang_rt_sem_acquire(SlangSemaphore* s, int64_t waits_since) {
  return run_in_thread<AcquireOperation, int64_t>(unwrap(s), waits_since);
}
SLANG_DEFINE_IN_COROUTINE(slang_rt_sem_acquire, AcquireOperation, int64_t,
                          (SlangSemaphore * s, int64_t waits_since), unwrap(s), waits_since)

int32_t slang_rt_sem_try_acquire(SlangSemaphore* s) {
  return unwrap(s)->try_acquire() ? 1 : 0;
}

void slang_rt_sem_release(SlangSemaphore* s) {
  unwrap(s)->release();
}

void slang_rt_sem_drop(SlangSemaphore* s) {
  delete unwrap(s);
}

SlangWaitGroup* slang_rt_wg_new(void) {
  return reinterpret_cast<SlangWaitGroup*>(new WaitGroup);
}

void slang_rt_wg_add(SlangWaitGroup* wg, int64_t delta) {
  unwrap(wg)->add(delta);
}

void slang_rt_wg_done(SlangWaitGroup* wg) {
  unwrap(wg)->add(-1);
}

void slang_rt_wg_wait(SlangWaitGroup* wg) {
  run_in_thread<WaitGroupOperation, Nothing>(unwrap(wg));
}
SLANG_DEFINE_IN_COROUTINE(slang_rt_wg_wait, WaitGroupOperation, Nothing, (SlangWaitGroup * wg),
                          unwrap(wg))

void slang_rt_wg_drop(SlangWaitGroup* wg) {
  delete unwrap(wg);
}

} // extern "C"
/// @endcond
