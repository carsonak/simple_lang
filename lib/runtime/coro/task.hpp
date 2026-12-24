/// @file
/// @brief One coroutine that was started with `cor`: its state, lifetime, result and cancelling.
///
/// What always holds:
///  - Only the thread that runs a task touches its frames and `private_`. Others reach it through
///    the functions below.
///  - A task is woken only by the winner of the claim on its current WaitRecord. Frames of
///    `llvm.coro` cannot stand a resume too many.
///  - Cancelling never touches another task. It marks this one and ends its wait; the task then
///    runs its own destructors, which cancel what it owns.
///
/// A task is one block: the Task, then room for its result. The frames of its functions are
/// separate, each freed as soon as its function ends, so a finished task whose handle is still kept
/// holds only its result, and any coroutine function can be the first one without a wrapper around
/// it.
///
/// Rejected: one packed word for state, flags and references. It saves a few atomic operations, but
/// every new flag would touch every transition.
#ifndef SLANG_RUNTIME_CORO_TASK_HPP
#define SLANG_RUNTIME_CORO_TASK_HPP

#include "../aligned_memory.hpp"
#include "sync_layer.hpp"
#include "task_fiber.hpp"
#include "wait_reason.hpp"
#include "wait_record.hpp"

#include "slang/runtime/coroutine_layout.h"

#include <cstddef>
#include <cstdint>
#include <utility>

namespace slang::rt {

/// @brief Head of the frame of every coroutine function.
///
/// Compiled code fills in and reads these fields itself; coroutine_layout.h names their places, and
/// task.cpp checks them.
struct alignas(SLANG_FRAME_HEADER_ALIGN) FrameHeader {
  void* handle = nullptr;                 ///< what llvm.coro.begin returned
  FrameHeader* caller = nullptr;          ///< null in the first function of a task
  Task* task = nullptr;                   ///< the same in every frame of a task
  const char* function_name = nullptr;    ///< for reports
  std::uint32_t callee_was_cancelled = 0; ///< the function called last gave no result
  std::uint32_t call_line = 0;            ///< where it was called; 0 without `--trace=lines`
};

/// @brief Why the running function gave control back; set just before that.
enum class StopReason : std::uint32_t {
  Waits = 0,       ///< its WaitRecord is linked, or claimed already
  SwitchFrame = 1, ///< called or returned: go on with Task::Private::frame
  Yields = 2,      ///< wants to go on later
  Ends = 3,        ///< the first function is at its end
};

/// @brief Where a task is in its life. The table in the design page lists who may make each change.
enum class TaskState : std::uint32_t {
  Queued,            ///< in a ready queue, or just taken from one
  Running,           ///< a worker is in one of its frames
  WokenWhileRunning, ///< its wait ended before its frame had stopped
  Suspended,         ///< waits, and will be woken by one claim
  Done,              ///< destructors have run
};

/// How many operations that need not wait a task may do in one turn. Two tasks that feed each other
/// would otherwise never let the others of their lane run.
inline constexpr std::uint32_t kOperationsPerTurn = 128;

/// @brief Destroys a result that nobody took.
using ResultDestructor = void (*)(void* result);

/// @brief One started coroutine. See the head of this file.
class alignas(kMallocAlign) Task {
public:
  Task() = default;
  Task(const Task&) = delete;
  Task& operator=(const Task&) = delete;
  ~Task() = default;

  /// @brief What only the running thread touches, and others once the task is done.
  ///
  /// It comes first, because compiled code sets `frame` and `stop_reason`.
  struct Private {
    FrameHeader* frame = nullptr;              ///< innermost function, resumed next
    StopReason stop_reason = StopReason::Ends; ///< why the frame has stopped
    std::uint32_t cleanup_depth = 0;           ///< above 0 in destructors, which are not cancelled
    std::uint32_t operations_left = 0;         ///< until it has to yield, see WaitOperation
    bool has_result = true;                    ///< false when it was cancelled before its end
    bool is_main = false;                      ///< the one of Scheduler::run_main()
    ResultDestructor destroy_result = nullptr; ///< null when that needs nothing
    std::size_t block_bytes = 0;               ///< the task with its result
    std::size_t result_offset = 0;             ///< from the start of the task
    std::uintptr_t started_at = 0;             ///< code address of the `cor`, for reports
    WaitReason wait_reason;                    ///< of its last wait, see look_at_wait()
    void* call_trace = nullptr;                ///< of `--instrument-functions`
    [[no_unique_address]] TaskFiber fiber;     ///< for `--race`; empty without
  };

  Private private_; ///< Not guarded; see Private for who may use it when.

  /// @brief Gives the task the function that it begins with. For whoever starts it.
  /// @param first The function's frame.
  /// @param stack_bytes Size of the stacks of workers, as in the scheduler's settings.
  void set_first_function(FrameHeader& first, std::size_t stack_bytes) {
    first.task = this;
    private_.frame = &first;
    private_.fiber.begin(first.function_name, stack_bytes);
  }

  /// @name Lifetime
  /// The task holds one reference to itself until it is done, its handle another.
  /// @{

  /// @brief Keeps the task until one more drop_reference().
  void add_reference() noexcept {
    references_.fetch_add(1, std::memory_order_relaxed);
  }

  /// @brief Gives a reference back; the last one frees the frame and the result.
  void drop_reference() noexcept;
  /// @brief add_reference() for somebody who only looks at tasks of others.
  ///
  /// ThreadSanitizer does not see it: looking puts nobody in an order, and the way on which the
  /// task was found is hidden too, so this would seem to be a race.
  void add_reference_to_look() noexcept;
  /// @brief drop_reference() for add_reference_to_look().
  void drop_reference_to_look() noexcept;
  /// @}

  /// @name For the worker that runs it
  /// @{

  /// @brief Called when a worker has taken it out of a queue, before it runs.
  void begin_running() noexcept;
  /// @brief Called after the frame has stopped in a wait.
  /// @return False when the wait has ended already: go on running it.
  [[nodiscard]] bool settle_into_wait() noexcept;
  /// @brief Called when a running task goes back to a queue by its own wish.
  void return_to_queue() noexcept;
  /// @brief Marks it done, wakes who waits for it, drops its own reference.
  void finish();
  /// @}

  /// @name For anybody with a reference
  /// @{

  /// @brief Asks the task to stop at its next wait or loop check.
  void request_cancel();
  /// @brief Lets it run on without a handle, and gives the handle's reference back.
  void detach();

  /// @brief Whether it was asked to stop.
  /// @return True from request_cancel() on, also inside destructors.
  [[nodiscard]] bool cancel_requested() const noexcept {
    return cancel_requested_.load(std::memory_order_relaxed);
  }

  /// @brief Whether its destructors have run.
  /// @return True once the result may be read.
  [[nodiscard]] bool is_done() const noexcept {
    return state_.load(std::memory_order_acquire) == TaskState::Done;
  }

  /// @}

  /// @name Waits of this task
  /// @{

  /// @brief Makes @p record the wait that request_cancel() ends. Its nodes are linked.
  /// @param record Record in one of this task's frames.
  /// @return False when the task was cancelled meanwhile and nobody else has ended the wait. The
  ///         record is then cancelled, and the task must not stop.
  [[nodiscard]] bool begin_wait(WaitRecord& record);
  /// @brief Forgets the current wait. Afterwards nobody reaches its record from here.
  void end_wait();

  /// @brief Shows what the task waits for. Any thread.
  /// @param look Called with the WaitReason while the task cannot go on, so that what is waited for
  ///        is alive. Not called when the task runs, or was woken.
  /// @return Whether it has waited all the time, so that what `look` saw is right.
  template <class Look> bool look_at_wait(Look look) {
    // The reason was written before begin_wait() took the lock, and is not written again before
    // end_wait() has taken it.
    const sync::LockScope scope(lock_);
    if (current_wait_ == nullptr || !current_wait_->is_open())
      return false;
    look(private_.wait_reason);
    // Ended meanwhile, for example by handing over a lock: then the task itself is the holder that
    // `look` has seen.
    return current_wait_->is_open();
  }

  /// @brief Lets it go on after its wait was claimed. For WaitRecord::wake().
  void wake_after_claim();
  /// @}

  /// @name Waiting for this task
  /// @{

  /// @brief Adds the one waiter, unless the task is done.
  /// @param node Node whose record is open.
  /// @return False when the task is done and nothing was linked.
  [[nodiscard]] bool link_joiner(WaitNode& node);
  /// @brief Takes the waiter out again, after which finish() cannot reach it.
  /// @param node Node given to link_joiner().
  void unlink_joiner(WaitNode& node);

  /// @}

  /// @brief Where the first function puts its result, behind the task.
  /// @return Memory of the size and alignment given at the start. Read it once the task is done.
  [[nodiscard]] void* result() noexcept {
    return reinterpret_cast<std::byte*>(this) + private_.result_offset;
  }

  /// @brief Size of the result.
  /// @return The size given at the start.
  [[nodiscard]] std::size_t result_bytes() const noexcept {
    return private_.block_bytes - private_.result_offset;
  }

  Task* next_in_queue = nullptr;     ///< guarded by the lock of the queue it is in
  Task* previous_detached = nullptr; ///< guarded by the lock of DetachedTasks
  Task* next_detached = nullptr;     ///< the same

private:
  /// Hands the frame from one worker to the next: whoever stops the task releases, and whoever
  /// takes it acquires. A waker releases what it wrote for a task that had not stopped yet.
  sync::Atomic<TaskState> state_{TaskState::Queued};
  /// Adding needs no order, since a reference is there already. Giving back releases, and the last
  /// one acquires, so that all others are done with the task before it is destroyed.
  sync::Atomic<std::uint32_t> references_{2};
  /// Hands nothing over: a loop that sees it a little later stops a little later. Waits look at it
  /// under the lock.
  sync::Atomic<bool> cancel_requested_{false};
  sync::Lock lock_;
  WaitRecord* current_wait_ SLANG_GUARDED_BY(lock_) = nullptr;
  WaitList joiners_ SLANG_GUARDED_BY(lock_);
  bool is_detached_ SLANG_GUARDED_BY(lock_) = false;
};

/// @brief Keeps a task from being freed while somebody looks at it who has no part in it.
// NOLINTNEXTLINE(cppcoreguidelines-special-member-functions): one assignment copies and moves
class TaskReference {
public:
  TaskReference() = default; ///< to no task

  /// @brief Adds a reference.
  /// @param task Task that is alive because somebody else has one.
  explicit TaskReference(Task& task) noexcept : task_(&task) {
    task.add_reference_to_look();
  }

  /// @brief Adds a reference to the same task.
  /// @param other May be to no task.
  TaskReference(const TaskReference& other) noexcept : task_(other.task_) {
    if (task_ != nullptr)
      task_->add_reference_to_look();
  }

  /// @brief Takes the reference over.
  /// @param other Afterwards to no task.
  TaskReference(TaskReference&& other) noexcept : task_(std::exchange(other.task_, nullptr)) {}

  /// @brief Gives the present reference back.
  /// @param other What it becomes; copied or moved.
  /// @return This.
  TaskReference& operator=(TaskReference other) noexcept {
    std::swap(task_, other.task_);
    return *this;
  }

  ~TaskReference() {
    if (task_ != nullptr)
      task_->drop_reference_to_look();
  }

  /// @brief The task.
  /// @return Null when this is to no task.
  [[nodiscard]] Task* get() const noexcept {
    return task_;
  }

  /// @brief The task, of which there has to be one.
  /// @return Never null.
  Task* operator->() const noexcept {
    return task_;
  }

  /// @brief The same as a reference.
  /// @return The task.
  Task& operator*() const noexcept {
    return *task_;
  }

  /// @brief Whether this is to a task.
  explicit operator bool() const noexcept {
    return task_ != nullptr;
  }

private:
  Task* task_ = nullptr;
};

/// @brief Where a task that became ready is put.
enum class Placement : std::uint8_t {
  Next, ///< runs soon on this worker: it was woken by, or started from, what runs now
  Last, ///< behind everybody: it gave up its turn
};

/// @brief Puts a task that is `Queued` where every worker can take it, and makes sure that one
///        will. The scheduler implements it; tasks know no more of it.
/// @param task Task that is in no queue.
/// @param placement Where in the queue.
void submit(Task& task, Placement placement);

/// @brief Lists a detached task until it is done. The scheduler implements both.
/// @param task Task that is not done; its lock is held.
/// @return False when the program ends already, so that the task has to be cancelled.
[[nodiscard]] bool remember_detached(Task& task);
/// @brief Takes a task that is done out of the list again.
/// @param task Task given to remember_detached().
void forget_detached(Task& task);

/// @brief Frees a task without references, and a result that nobody took. coroutine_memory
///        implements it.
/// @param task Task that is done, or never ran.
void destroy_task(Task& task) noexcept;

} // namespace slang::rt

#endif // SLANG_RUNTIME_CORO_TASK_HPP
