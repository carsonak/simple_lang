/// @file
/// @brief Locks and wait groups that know about coroutines.

#ifndef SLANG_RUNTIME_RT_SYNC_H
#define SLANG_RUNTIME_RT_SYNC_H

#include "slang/runtime/rt_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/// @brief Opaque runtime handle to a coroutine-aware mutex.
typedef struct SlangMutex SlangMutex;

/// @brief Opaque runtime handle to a counting semaphore.
typedef struct SlangSemaphore SlangSemaphore;

/// @brief Opaque runtime handle to a WaitGroup barrier.
typedef struct SlangWaitGroup SlangWaitGroup;

/// @brief Allocates a new unlocked SlangMutex.
/// @return Owning SlangMutex handle.
SlangMutex* slang_rt_mutex_new(void);

/// @brief Acquires @p m, yielding cleanly if contended.
/// @param m Mutex handle.
void slang_rt_mutex_lock(SlangMutex* m);

/// @brief Attempts to acquire @p m without blocking.
/// @param m Mutex handle.
/// @return `1` if acquired, `0` if already locked.
int32_t slang_rt_mutex_try_lock(SlangMutex* m);

/// @brief Releases @p m.
/// @param m Mutex handle.
void slang_rt_mutex_unlock(SlangMutex* m);

/// @brief Destroys and frees a SlangMutex (`NULL`-safe).
/// @param m Mutex handle.
void slang_rt_mutex_drop(SlangMutex* m);

/// @brief Allocates a counting semaphore initialized with @p permits.
/// @param permits Initial permit count (`>= 0`).
/// @return Owning SlangSemaphore handle.
SlangSemaphore* slang_rt_sem_new(int64_t permits);

/// @brief Decrements @p s, waiting cleanly if zero permits remain.
/// @param s Semaphore handle.
void slang_rt_sem_acquire(SlangSemaphore* s);

/// @brief Attempts to acquire one permit without blocking.
/// @param s Semaphore handle.
/// @return `1` if acquired, `0` otherwise.
int32_t slang_rt_sem_try_acquire(SlangSemaphore* s);

/// @brief Increments @p s by one permit and wakes a waiter.
/// @param s Semaphore handle.
void slang_rt_sem_release(SlangSemaphore* s);

/// @brief Destroys and frees a SlangSemaphore (`NULL`-safe).
/// @param s Semaphore handle.
void slang_rt_sem_drop(SlangSemaphore* s);

/// @brief Allocates a new SlangWaitGroup with counter `0`.
/// @return Owning SlangWaitGroup handle.
SlangWaitGroup* slang_rt_wg_new(void);

/// @brief Adds @p delta to the WaitGroup counter.
/// @param wg WaitGroup handle.
/// @param delta Signed counter adjustment.
void slang_rt_wg_add(SlangWaitGroup* wg, int64_t delta);

/// @brief Decrements the WaitGroup counter by `1` and wakes waiters when zero.
/// @param wg WaitGroup handle.
void slang_rt_wg_done(SlangWaitGroup* wg);

/// @brief Blocks until the WaitGroup counter reaches `0`.
/// @param wg WaitGroup handle.
void slang_rt_wg_wait(SlangWaitGroup* wg);

/// @brief Destroys and frees a SlangWaitGroup (`NULL`-safe).
/// @param wg WaitGroup handle.
void slang_rt_wg_drop(SlangWaitGroup* wg);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // SLANG_RUNTIME_RT_SYNC_H
