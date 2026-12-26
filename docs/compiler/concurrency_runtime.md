# The Concurrency Runtime

How coroutines, channels and locks work inside, what always holds, and how to add to them. Read it before changing anything in `lib/runtime/coro/`. What programs see is in [Memory and Coroutines](../memory_and_coroutines.md).

## The idea

A coroutine is a function that can stop and give its thread back. **Tasks** are started coroutines. **Workers** are threads that take ready tasks from queues and run them. Everything a task can wait for, from another task to a channel, uses the same small mechanism, the **wait record**. The scheduler does not know what tasks wait for, and channels and locks do not know the scheduler.

```mermaid
flowchart LR
    CODE["compiled code"] --> ABI["runtime_abi"]
    ABI --> OPS["things to wait for:<br/>task_join, channel, select,<br/>mutex, semaphore, wait_group"]
    OPS --> WAIT["wait_operation,<br/>wait_record"]
    WAIT --> TASK["task"]
    TASK -- "submit()" --> SCHED["scheduler:<br/>ready_queue, worker_pool,<br/>worker, monitor"]
    SCHED --> SYNC["sync_layer:<br/>real or simulated"]
```

## Rules that always hold

| # | Rule | What it prevents | Kept by |
| --- | --- | --- | --- |
| R1 | Only its own thread touches a worker's private data. Nobody takes it away; another thread makes up for one that is blocked or stuck. | races after a handover | `Worker::current()` is the only way to it |
| R2 | A ready task enters a queue through `submit()`, where every worker can take it. | tasks nobody sees | `ReadyQueue` has no other entrance |
| R3 | A task that yields goes behind all others. | starvation | simulator |
| R4 | Whoever adds a task adds it first and then looks for a free worker. Whoever goes to sleep announces it first and then looks at the queues again. | lost wakeups | `WorkerPool` is the only place that sleeps |
| R5 | A wait ends once. Whoever claims its record wakes the task; everybody else goes on to the next waiter. | double wakeups, lost values | `WaitRecord` |
| R6 | A node is linked and unlinked under the lock of what it waits for, and leaves every list before its frame goes on. | use of freed memory | thread-safety annotations, AddressSanitizer |
| R7 | After handing on a task or a record, do not touch it again unless you hold a reference. | use of freed memory | simulator, AddressSanitizer |
| R8 | A cancel sets a flag and claims the current wait, nothing else. The cancelled task cleans up itself, and cancels its own children by dropping their handles. | walks through foreign tasks | `Task::request_cancel` knows no other task |
| R9 | What belongs to a task is stored in the task, not in each frame. | skipped destructors | `FrameHeader` has no such field |
| R10 | Atomics, locks, threads and clocks are named in `sync_layer.hpp` only. | code that the simulator cannot see | a test reads the sources |

## Waiting

An operation that may wait is a class derived from `WaitOperation`. It lies in the frame of the function that waits, together with its record and nodes.

1. `start` returns at once when the task was cancelled before.
2. Under the lock of the thing: is it ready? Then take it, and do not stop. Otherwise link a node. Nobody else knows the record before this, so taking needs no claim.
3. The record becomes the task's current wait. A cancel that came since step 1 is noticed here.
4. The function stops, and the worker marks the task `Suspended`. When somebody has claimed the record by then, it goes on at once instead.
5. Whoever makes the thing ready claims the first waiter under the lock, passes the value, gives the lock back, and wakes the task.
6. `finish` unlinks what a cancel left behind and tells whether the wait was cancelled.

`Mutex`, `Semaphore`, and `RwLock` writers do step 5 differently. Handing a lock or permit over each time would need a switch between tasks for every turn, so it is left free and a task that is running already may take it before the woken one. That waiter then retries and waits again at the front, and receives a direct handoff after a millisecond of waiting (`kPatienceNs = 1_000_000`). On `Mutex`, an uncontended lock, unlock, or barging acquisition is a single atomic CAS on a bit-packed state word (`state_`, bit 1 = waiters) without taking `sync::Lock`; `mutex.hpp` explains why no waiter is forgotten. On `RwLock`, readers still enter by direct batch handoff and never barge while a writer is queued or woken, so waiting writers cannot starve.

When a value and a cancel arrive together, the value wins. The task then notices the cancel at its next wait or loop check, so no value is ever lost.

## Waiting for the world outside

Time, pipes and other programs do not come from a task, so somebody has to look for them. `OutsideEvents` has both sources: the `TimerHeap` and the `Poller`.

- **Who looks**: a worker without work sleeps in `OutsideEvents::sleep()`, one at a time, until the next timer, a ready descriptor, or new work. A busy worker looks every 61 turns, and the monitor looks when all of them are busy. So there is no thread just for this.
- **Try first**: an operation on a descriptor, such as `slang_rt_io_try_read`, is tried at once, and tells in `seen` how often the descriptor had become ready before the try. Only when nothing was there does `slang_rt_io_wait` wait for a change since `seen`. A change in between is therefore never missed.
- **Descriptors** are registered once, for both sides, when first waited for. Only the owner closes one, when nobody waits for it. Its `Descriptor` is used again but never freed, because an event for it may still be on its way.
- **Another program** is a descriptor too (a `pidfd`), which is ready when the program has ended. Waiting for one needed no change in the scheduler.
- **Another system** needs an implementation of `poller.hpp`, `system_io.hpp` and `system_process.hpp`; `epoll_poller.cpp`, `posix_io.cpp` and `posix_process.cpp` are those for Linux. `task_fiber.cpp`, only for `--race`, asks the system for stacks. No other file of `lib/runtime/coro/` includes system headers for this, which a test checks.

## Waiting forever

- **A circle** (`RT0026`): a task that is about to wait for a task or a lock follows who waits for whom. The one that closes the circle reports it, also when the rest of the program goes on.
- **Nobody left** (`RT0026`): when all workers sleep, no timer runs and no descriptor is waited for, nothing can wake a waiting task any more. `Scheduler::on_all_sleep` finds this. A program without a scheduler is asked when its only thread is about to wait.
- **Left behind by a test** (`RT0027`): `slangc test` looks at the detached tasks when a test returns.
- **Locks in different orders** (`RT0028`), with `--race`: `LockOrder` remembers which lock was taken while which other was held, and reports an order that contradicts it, even when the run itself did not get stuck.
- **Where**: only the innermost function of a coroutine is on a stack, and none while it waits. Each frame therefore knows its caller and, with `--trace=lines`, the line of its call. `call_places.hpp` follows them for traces and reports, which go on at least to the first function outside of `std`.

## The end of a program

`end_program()` runs when `main` has returned: it cancels the detached tasks, waits for them (`exit_wait.hpp`), joins the threads and destroys the scheduler.

- **The wait has a limit**, since a C function cannot be interrupted and a destructor may hang. It is never passed over in silence: a report comes after 3 seconds, and another one when the program gives up. Tests stop with `RT0027` then.
- **Which thread waits**: `main` may end on another thread while the one it began on is stuck in a coroutine, for example in a call of C. So the thread on which it ends makes the exit status and does the waiting (`Scheduler::on_main_ended`), and ends the process itself when the time is over.
- **After giving up** the stuck threads still run, so nothing they may use is destroyed: compiled programs and `slangc run` end with `slang_rt_process_exit()`, not by returning from `main`.
- **Signals**: `restore_stop_signals()` comes first. Nobody reads the requests of `process.stop_requests()` any more, so Ctrl-C has to end the process again.
- **The calls of a running task** are written down by its own thread, which `running_calls.cpp` interrupts with a signal. That may end a call of the system early, so it is done only here and only for `SLANG_EXIT_DETAIL=calls`.

## Finding races in programs

ThreadSanitizer takes two threads that use the same lock for ordered. All tasks pass through the locks of the scheduler, so without help it would miss most races between tasks. `race_view.hpp` hides the scheduler, and says where a task really goes on after another: after whoever started or woke it, and after its own last turn. Channels, locks and tasks stay visible, because their order is real.

It also takes all that one thread does for ordered. So each task gets a *fiber*, a name under which a worker acts during the turns of the task (`task_fiber.hpp`), and a stack of its own, on which it does not meet variables of other tasks. Races are then found with a single worker too. Go does the same with its goroutines.

- New code in the scheduler that a task calls gets a `Hidden`; new things to wait for need nothing.
- **What belongs to a thread**, such as a `Worker` or a `thread_local` variable, is now used by many fibers in no order. Code that a task calls hides what it does with it, as `region_descriptors.hpp`, or does without it: with `--race` neither frames, nor blocks of regions, nor the buffer of `println` are kept for reuse.
- **At most 1,000 tasks at a time** have a fiber, because a busy one takes up to half a megabyte. Any further task acts under the name of its worker, as an ordinary function would. The program says at its end when that happened.
- **Costs**: starting a task and waiting for it takes about ten times as long with a fiber as without one, mostly to get a stack that ThreadSanitizer knows nothing about yet.
- **The order of ready tasks** is changed at random, so that a test does not always see the usual one. `SLANG_SCHED_SEED` picks another order.
- A race can still be missed: between accesses at the very same moment, or when much has happened in between. No report is no proof.
- `SLANG_RACE_RUNTIME=1` hides nothing, to look for races in the runtime itself; tasks then have no fibers. The quick check runs the coroutine programs both ways.
- **An object** made with `--emit=obj` refers to `slang_rt_built_with_race`, `slang_rt_built_with_asan` or `slang_rt_built_without_sanitizer`, which only the fitting runtime has. Parts with different options cannot be linked into a program that would report wrong races, or none.

## Compiled code

A function that may wait exists twice: as a plain function that blocks its thread while waiting, and as a coroutine, `NAME$coro`. The first field in a coroutine's frame is a `FrameHeader`. `include/slang/runtime/coroutine_layout.h` names the places that compiled code reads and writes itself.

- **Alignment**: whoever asks for memory says how aligned it has to be, since that depends on the type and on the system. For a frame it is `llvm.coro.align`; for the result of a task, the values of a channel and everything else in memory it is the `align_of` of the type. See [Differences between systems](layout.md#differences-between-systems).
- **Calls**: the caller makes the callee's frame, tells the worker to switch to it, and stops. When the callee has ended, the worker goes on with the caller, which destroys the callee's frame. No C++ stack grows with the depth of calls. Short `@[inline]` suspending wrappers (such as `Mutex.lock`, `RwLock.read`/`write`, and `Semaphore.acquire`, which try a non-blocking fast path before calling a `@[noinline]` slow path) are instead inlined directly into a coroutine caller (`CallEmitter::emit_inline_coro_call`), avoiding any callee frame allocation on the uncontended fast path while preserving caller cancellation cleanup and debug locations.
- **Operations**: for each runtime function `NAME` that may wait, there are `NAME`, which blocks the thread, `NAME_start` and `NAME_finish`. In `std` it is declared once, marked `@[suspends]`; the compiler picks the right ones. A new one therefore needs no change in the compiler.
- **Temporaries**: a value without a name, such as the array in `first(["one", "two"])`, has to be in the caller's frame when the called function may read it after a stop. LLVM does not see such a use, so `lib/codegen/coroutine_temporaries.hpp` finds these values and marks them. Named variables are always marked.
- **Cancelling**: when an operation or a called function reports that it was cancelled, the function runs its destructors, reports the same to its caller, and ends. In destructors a task cannot be cancelled.
- **Loops**: every loop in a coroutine asks now and then whether to yield or to stop. The loops of a nest share one budget of work, so they run in long stretches without asking, and LLVM still vectorizes them. `lib/codegen/coro_loops.hpp` tells how, and the longest time between two questions. At `-O1` and above, `lib/codegen/coro_loop_outline.cpp` outlines yield-free memory-writing loops into `noinline` plain helpers with `noalias` parameters so coroutine frame allocation does not inhibit alias analysis or auto-vectorization.
- **Calls in a loop**: how much a called function does at most is worked out before code is made (`lib/hir/work_bounds.cpp`) and noted on its declaration, so a loop knows it for functions of other modules too. A loop that calls a function with loops, recursion or an unknown body asks at every turn. The bound is part of a module's interface: when it changes, the modules that import it are compiled again.
- **Functions that only have loops** get the coroutine form too, for when something starts them with `cor`. Ordinary calls run their plain form.

## Adding something to wait for

1. A class with a `sync::Lock` and a `WaitList` in a file of its own.
2. A class derived from `WaitOperation` with `start` and `finish`; `semaphore.cpp` is the shortest example.
3. The three functions in `runtime_abi.cpp`, one macro line in the header, and the `@[suspends]` declaration in `std`.
4. A source in `tests/runtime/coro/test_wait_sources.cpp`. It says how the thing gets ready; `check_wait_source()` then tries the races between waiting, waking and cancelling.
5. A `.sl` program under `tests/lang/coroutines/`.

If this takes a change in `task`, `worker` or `worker_pool`, the design is wrong somewhere: stop and find out where.

## Changing the scheduler

The simulator runs the real sources with simulated threads and tries the orderings, see [Testing](../testing.md). A change to `worker_pool`, `scheduler` or `task` comes with a scenario that fails without it. To see whether the scenarios notice a mistake, make one: remove the second look before sleeping, or put a yielding task at the front, and run `test_concurrency`.

The simulator does not model weak memory orders, so use sequentially consistent operations unless a comment proves that less is enough. ThreadSanitizer finds races on plain variables; it does not understand fences, so there are none.

## Rejected

- **Taking the queue away from a thread that runs too long**, as the first version did: the thread may touch it at any moment. Another worker steals from the queue instead.
- **A private slot for the next task**: other workers do not see it. The front of the locked queue does the same job.
- **Handing a `Mutex` to the next one each time**: 8 tasks on one worker then needed about 350 ns a turn.
- **Lock-free queues**: many more states to get right. They need a measurement that asks for them.
- **Following pointers from task to task when cancelling**: each of these tasks could end meanwhile.
- **Fields in thread-local storage without the layer**: simulated threads share one OS thread.
