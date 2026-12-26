/// @file
/// @brief Runtime side of `std.sync`: locks on which a coroutine waits without holding a thread.
///
/// Operations that may wait come as three functions, see `rt_coro.h`.
#ifndef SLANG_RUNTIME_RT_SYNC_H
#define SLANG_RUNTIME_RT_SYNC_H

#include "slang/runtime/rt_coro.h"
#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// Lock of `std.sync.Mutex`.
typedef struct SlangMutex SlangMutex;
/// Lock for several readers or one writer.
typedef struct SlangRwLock SlangRwLock;
/// Permits of `std.sync.Semaphore`.
typedef struct SlangSemaphore SlangSemaphore;
/// Count of `std.sync.WaitGroup`.
typedef struct SlangWaitGroup SlangWaitGroup;

/// @brief Makes a free mutex.
/// @return The mutex.
SlangMutex* slang_rt_mutex_new(void);
/// @brief Tries to take the mutex, waiting for it if need be. Traps when the coroutine has it
///        already.
///
/// Somebody else may be faster when it gets free. So call it until it gives 0.
/// @param m Mutex.
/// @param waits_since 0 the first time, then what the last call gave.
/// @return 0 when the caller has it now.
SLANG_WAIT_OPERATION(int64_t, slang_rt_mutex_lock, SlangMutex* m, int64_t waits_since);
/// @brief Takes the mutex if it is free.
/// @param m Mutex.
/// @return 1 when the caller has it now.
int32_t slang_rt_mutex_try_lock(SlangMutex* m);
/// @brief Fast atomic acquire for `Mutex.lock()` before entering the suspending slow path.
///
/// Always returns 0 when lock-order checking (`--race`) is active so the full path runs.
/// @param m Mutex.
/// @return 1 when the caller has it now.
int32_t slang_rt_mutex_try_lock_fast(SlangMutex* m);
/// @brief Gives the mutex back, and wakes whoever waits longest.
/// @param m Mutex that the caller has.
void slang_rt_mutex_unlock(SlangMutex* m);
/// @brief Frees a mutex that nobody uses.
/// @param m Mutex, or null.
void slang_rt_mutex_drop(SlangMutex* m);

/// @brief Makes a free lock for readers and writers.
/// @return The lock.
SlangRwLock* slang_rt_rwlock_new(void);
/// @brief Takes the lock together with other readers.
/// @param l The lock.
SLANG_WAIT_OPERATION(void, slang_rt_rwlock_read, SlangRwLock* l);
/// @brief Fast non-blocking read acquire for `RwLock.read()` before entering the suspending path.
/// @param l The lock.
/// @return 1 when the caller has a read lock now.
int32_t slang_rt_rwlock_try_read_fast(SlangRwLock* l);
/// @brief Takes the lock alone. Traps when the coroutine has it already for writing.
///
/// Another running writer may barge when it gets free. Call until it returns 0.
/// @param l The lock.
/// @param waits_since 0 the first time, then what the last call returned.
/// @return 0 when the caller holds the write lock now.
SLANG_WAIT_OPERATION(int64_t, slang_rt_rwlock_write, SlangRwLock* l, int64_t waits_since);
/// @brief Fast non-blocking write acquire for `RwLock.write()` before entering the suspending path.
/// @param l The lock.
/// @return 1 when the caller has the write lock now.
int32_t slang_rt_rwlock_try_write_fast(SlangRwLock* l);
/// @brief Gives back what slang_rt_rwlock_read() took.
/// @param l The lock.
void slang_rt_rwlock_end_read(SlangRwLock* l);
/// @brief Gives back what slang_rt_rwlock_write() took.
/// @param l The lock.
void slang_rt_rwlock_end_write(SlangRwLock* l);
/// @brief Frees a lock that nobody uses.
/// @param l The lock.
void slang_rt_rwlock_drop(SlangRwLock* l);

/// @brief Makes a semaphore.
/// @param permits Free permits; below 0 counts as 0.
/// @return The semaphore.
SlangSemaphore* slang_rt_sem_new(int64_t permits);
/// @brief Takes a permit, waiting if none is free.
///
/// A running coroutine may barge when a permit is released. Call until it returns 0.
/// @param s Semaphore.
/// @param waits_since 0 the first time, then what the last call returned.
/// @return 0 when the caller has a permit now.
SLANG_WAIT_OPERATION(int64_t, slang_rt_sem_acquire, SlangSemaphore* s, int64_t waits_since);
/// @brief Takes a permit if there is one.
/// @param s Semaphore.
/// @return 1 when the caller has it now.
int32_t slang_rt_sem_try_acquire(SlangSemaphore* s);
/// @brief Gives a permit back.
/// @param s Semaphore.
void slang_rt_sem_release(SlangSemaphore* s);
/// @brief Frees a semaphore that nobody uses.
/// @param s Semaphore, or null.
void slang_rt_sem_drop(SlangSemaphore* s);

/// @brief Makes a wait group with count 0.
/// @return The group.
SlangWaitGroup* slang_rt_wg_new(void);
/// @brief Changes the count. Traps when it would fall below 0.
/// @param wg Group.
/// @param delta What to add.
void slang_rt_wg_add(SlangWaitGroup* wg, int64_t delta);
/// @brief Takes 1 from the count.
/// @param wg Group.
void slang_rt_wg_done(SlangWaitGroup* wg);
/// @brief Waits until the count is 0.
/// @param wg Group.
SLANG_WAIT_OPERATION(void, slang_rt_wg_wait, SlangWaitGroup* wg);
/// @brief Frees a group that nobody uses.
/// @param wg Group, or null.
void slang_rt_wg_drop(SlangWaitGroup* wg);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_SYNC_H
