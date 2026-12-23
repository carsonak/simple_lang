/// @file
/// @brief Making, entering and reusing the fibers of tasks.

#include "task_fiber.hpp"

#ifdef SLANG_RT_RACE_DETECTOR

#include "../rt_unwatched.hpp"
#include "sync_layer.hpp"

#include "slang/runtime/rt_panic.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <sanitizer/tsan_interface.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

namespace slang::rt {

/// @brief One fiber. It is made once and then used for one task after the other.
struct TaskFiber::State {
  void* name = nullptr;         ///< under which the task acts; made for each task
  void* worker_name = nullptr;  ///< under which the worker acts that runs the task
  std::byte* mapping = nullptr; ///< a page that nobody may touch, and above it the stack
  std::size_t mapping_bytes = 0;
  ucontext_t inside{}; ///< where the task's stack goes on
  ucontext_t worker{}; ///< where the worker goes on
  Turn turn = nullptr; ///< what to do next on the stack, with the two below
  Worker* turn_worker = nullptr;
  Task* turn_task = nullptr;
  State* next_free = nullptr;

  static sync::Lock lock;
  static State* first_free SLANG_GUARDED_BY(lock); ///< of tasks that have ended, with their stacks
  static std::size_t count SLANG_GUARDED_BY(lock); ///< in use

  /// @brief Makes the stack empty, for the first time or again.
  ///
  /// The new memory also makes ThreadSanitizer forget who has used the old one. The next task is in
  /// no order with that.
  /// @param stack_bytes Size of the stack, a multiple of the page size.
  void map_stack(std::size_t stack_bytes);
  /// @brief Makes the next switch call run_turns().
  void prepare_stack();
  /// @brief The only function that begins on the stack. Never returns.
  /// @param high Upper half of the address of the State; `makecontext` only passes `int`s.
  /// @param low Lower half of it.
  static void run_turns(unsigned high, unsigned low);
};

sync::Lock TaskFiber::State::lock;
TaskFiber::State* TaskFiber::State::first_free = nullptr;
std::size_t TaskFiber::State::count = 0;

namespace {

sync::Atomic<bool> g_was_one_missing{false};

std::size_t page_bytes() noexcept {
  static const auto kBytes = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
  return kBytes;
}

/// @brief The size of a stack in whole pages.
/// @param wanted Bytes; 0 for the size that new threads get.
std::size_t whole_stack_bytes(std::size_t wanted) noexcept {
  constexpr std::size_t kLeast = std::size_t{64} * 1024;
  wanted = std::max(wanted == 0 ? sync::Thread::default_stack_bytes() : wanted, kLeast);
  return (wanted + page_bytes() - 1) / page_bytes() * page_bytes();
}

/// @brief Runs the handlers of signals that came during the turn.
///
/// ThreadSanitizer keeps a signal until the code under the same name calls one of the C functions
/// that it replaces. A task that computes calls none, and it may be long until its next turn.
void handle_kept_signals() noexcept {
  std::size_t (*volatile const any_replaced_function)(const char*) = &std::strlen;
  (void)any_replaced_function("");
}

} // namespace

void TaskFiber::State::map_stack(std::size_t stack_bytes) {
  if (mapping != nullptr && mapping_bytes != page_bytes() + stack_bytes) {
    ::munmap(mapping, mapping_bytes);
    mapping = nullptr;
  }
  const bool is_new = mapping == nullptr;
  mapping_bytes = page_bytes() + stack_bytes;
  // Reserves nothing: most stacks stay nearly empty.
  constexpr int kFlags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_STACK;
  void* const mapped =
      ::mmap(is_new ? nullptr : mapping + page_bytes(), is_new ? mapping_bytes : stack_bytes,
             PROT_READ | PROT_WRITE, kFlags | (is_new ? 0 : MAP_FIXED), -1, 0);
  if (mapped == MAP_FAILED || (is_new && ::mprotect(mapped, page_bytes(), PROT_NONE) != 0))
    slang_rt_panic("RT0003", "out of memory for the stack of a coroutine with --race");
  if (is_new)
    mapping = static_cast<std::byte*>(mapped);
}

void TaskFiber::State::prepare_stack() {
  (void)::getcontext(&inside);
  inside.uc_stack.ss_sp = mapping + page_bytes();
  inside.uc_stack.ss_size = mapping_bytes - page_bytes();
  inside.uc_link = nullptr;
  const auto address = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(this));
  ::makecontext(&inside, reinterpret_cast<void (*)()>(&State::run_turns), 2,
                static_cast<unsigned>(address >> 32U), static_cast<unsigned>(address));
}

// ThreadSanitizer must not note a call under one name and its end under another.
SLANG_RT_UNWATCHED void TaskFiber::State::run_turns(unsigned high, unsigned low) {
  auto& self =
      *reinterpret_cast<State*>(static_cast<std::uintptr_t>((std::uint64_t{high} << 32U) | low));
  for (;;) {
    self.turn(*self.turn_worker, *self.turn_task);
    handle_kept_signals();
    __tsan_switch_to_fiber(self.worker_name, __tsan_switch_to_fiber_no_sync);
    (void)::swapcontext(&self.inside, &self.worker);
  }
}

void TaskFiber::make(const char* name, std::size_t stack_bytes) {
  if (is_runtime_checked())
    return; // nothing is hidden, so the workers' own data would seem to be raced for
  State* state = nullptr;
  {
    const Hidden from_race_detector; // or all tasks would seem to be started in an order
    const sync::LockScope scope(State::lock);
    if (State::count == kMostFibers) {
      g_was_one_missing.store(true);
      return;
    }
    ++State::count;
    state = State::first_free;
    if (state != nullptr)
      State::first_free = state->next_free;
  }
  {
    const Hidden from_race_detector;
    if (state == nullptr)
      state = new State;
    const std::size_t whole_bytes = whole_stack_bytes(stack_bytes);
    if (state->mapping_bytes != page_bytes() + whole_bytes)
      state->map_stack(whole_bytes);
    state->prepare_stack();
  }
  // Not hidden: the task comes after what its starter has done, and reports show where that was.
  void* const fiber = __tsan_create_fiber(0);
  if (name != nullptr)
    __tsan_set_fiber_name(fiber, name);
  const Hidden from_race_detector;
  state->name = fiber;
  state_ = state;
}

SLANG_RT_UNWATCHED void TaskFiber::switch_and_run(Turn turn, Worker& worker, Task& task) const {
  State& state = *state_;
  state.turn = turn;
  state.turn_worker = &worker;
  state.turn_task = &task;
  state.worker_name = __tsan_get_current_fiber();
  __tsan_switch_to_fiber(state.name, __tsan_switch_to_fiber_no_sync);
  (void)::swapcontext(&state.worker, &state.inside);
}

void TaskFiber::free() const noexcept {
  if (state_ == nullptr)
    return;
  __tsan_destroy_fiber(state_->name);
  state_->map_stack(state_->mapping_bytes - page_bytes());
  const sync::LockScope scope(State::lock);
  state_->next_free = State::first_free;
  State::first_free = state_;
  --State::count;
}

bool TaskFiber::was_one_missing() noexcept {
  return g_was_one_missing.load();
}

} // namespace slang::rt

#endif // SLANG_RT_RACE_DETECTOR
