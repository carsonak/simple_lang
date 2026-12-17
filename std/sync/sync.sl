/// @file std/sync/sync.sl
/// @brief Atomic primitives and coroutine-aware Mutex, Semaphore, and WaitGroup.

import std.core;

@[intrinsic("atomic_load")]
fun __sync_load![T: Word](p: *T) -> T;
@[intrinsic("atomic_store")]
fun __sync_store![T: Word](p: *mut T, v: T);
@[intrinsic("atomic_swap")]
fun __sync_swap![T: Word](p: *mut T, v: T) -> T;
@[intrinsic("atomic_compare_exchange")]
fun __sync_compare_exchange![T: Word](p: *mut T, expected: T, desired: T) -> bool;
@[intrinsic("atomic_add")]
fun __sync_add![T: Word](p: *mut T, v: T) -> T;
@[intrinsic("atomic_sub")]
fun __sync_sub![T: Word](p: *mut T, v: T) -> T;

extern "C" fun slang_rt_mutex_new() -> RawPtr;
extern "C" fun slang_rt_mutex_lock(m: RawPtr);
extern "C" fun slang_rt_mutex_try_lock(m: RawPtr) -> i32;
extern "C" fun slang_rt_mutex_unlock(m: RawPtr);
extern "C" fun slang_rt_mutex_drop(m: RawPtr);

extern "C" fun slang_rt_sem_new(permits: i64) -> RawPtr;
extern "C" fun slang_rt_sem_acquire(s: RawPtr);
extern "C" fun slang_rt_sem_try_acquire(s: RawPtr) -> i32;
extern "C" fun slang_rt_sem_release(s: RawPtr);
extern "C" fun slang_rt_sem_drop(s: RawPtr);

extern "C" fun slang_rt_wg_new() -> RawPtr;
extern "C" fun slang_rt_wg_add(wg: RawPtr, delta: i64);
extern "C" fun slang_rt_wg_done(wg: RawPtr);
extern "C" fun slang_rt_wg_wait(wg: RawPtr);
extern "C" fun slang_rt_wg_drop(wg: RawPtr);

/// A value that coroutines may read and change at the same time, through a shared
/// pointer (`*Atomic![T]`). `T` is an integer of 8, 16, 32, or 64 bits, a `bool`,
/// or a `char`; for anything larger there is `Mutex`.
///
/// Each operation happens as a whole, and all coroutines see all of them in the
/// same order. Two operations in a row are not one: use `fetch_add` instead of
/// `load` and `store`, and `compare_exchange` where there is no such method.
///
/// ```slang run
/// import std.sync;
///
/// fun count(n: *sync.Atomic![i64]) { for _ <- 0..1000 { _ = n.fetch_add(1); } }
///
/// fun main() {
///     const n = sync.Atomic![i64]();
///     const a = cor count(n.&);
///     const b = cor count(n.&);
///     wait a;
///     wait b;
///     println(f"{n.load()}");
/// }
/// ```
///
/// ```text output
/// 2000
/// ```
@[cell]
pub struct Atomic![T: Word] {
    value: T;

    /// Without `initial` it starts as 0, `false`, or the first `char`.
    pub fun new(initial: T = T()) -> Self {
        return Atomic![T].{ value: initial };
    }

    /// The value, writable by every holder of a `*Self`: atomic operations
    /// are what make sharing it safe.
    @[unsafe]
    fun place(self: *Self) -> *mut T {
        return self.value.& as RawPtr as *mut T;
    }

    /// The value now.
    pub fun load(self: *Self) -> T {
        return __sync_load(self.value.&);
    }

    /// Replaces the value.
    @[unsafe]
    pub fun store(self: *Self, value: T) {
        __sync_store(self.place(), value);
    }

    /// Replaces the value and returns the old one.
    @[unsafe]
    pub fun swap(self: *Self, value: T) -> T {
        return __sync_swap(self.place(), value);
    }

    /// Replaces the value with `desired` if it is `expected`, and says whether
    /// it was.
    @[unsafe]
    pub fun compare_exchange(self: *Self, expected: T, desired: T) -> bool {
        return __sync_compare_exchange(self.place(), expected, desired);
    }
}

/// Adds `delta` and returns the value before that. A sum that does not fit wraps,
/// in every build.
@[unsafe]
pub fun Atomic![T: Word + Numeric].fetch_add(self: *Self, delta: T) -> T {
    return __sync_add(self.place(), delta);
}

/// Subtracts `delta` and returns the value before that. A difference that does not
/// fit wraps, in every build.
@[unsafe]
pub fun Atomic![T: Word + Numeric].fetch_sub(self: *Self, delta: T) -> T {
    return __sync_sub(self.place(), delta);
}

pub struct MutexGuard![T] {
    handle: RawPtr;
    data_ptr: *mut T;

    /// Lends the protected value; valid while the guard lives.
    pub fun get(self: *Self) -> *T {
        return self.data_ptr;
    }

    pub fun get_mut(self: *mut Self) -> *mut T {
        return self.data_ptr;
    }

    pub fun set(self: *mut Self, val: T) {
        self.data_ptr.* = move val;
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if (self.handle as usize) != 0 {
            slang_rt_mutex_unlock(self.handle);
            self.handle = 0 as RawPtr;
        }
    }
}

@[cell]
@[coroutines(any)]
pub struct Mutex![T] {
    handle: RawPtr;
    value: T;

    @[unsafe]
    pub fun new(val: T) -> Self {
        return Mutex![T].{ handle: slang_rt_mutex_new(), value: move val };
    }

    /// Waits for the lock. Any number of holders of a `*Mutex` may call it;
    /// the guard is the only way to the value until it is destroyed.
    @[unsafe]
    pub fun lock(self: *Self) -> MutexGuard![T] {
        slang_rt_mutex_lock(self.handle);
        return MutexGuard![T].{ handle: self.handle, data_ptr: self.value.& as RawPtr as *mut T };
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if (self.handle as usize) != 0 {
            slang_rt_mutex_drop(self.handle);
            self.handle = 0 as RawPtr;
        }
    }
}

@[coroutines(any)]
pub struct Semaphore {
    handle: RawPtr;

    @[unsafe]
    pub fun new(permits: i64) -> Self {
        return Semaphore.{ handle: slang_rt_sem_new(permits) };
    }

    @[unsafe]
    pub fun acquire(self: *Self) {
        slang_rt_sem_acquire(self.handle);
    }

    @[unsafe]
    pub fun try_acquire(self: *Self) -> bool {
        return slang_rt_sem_try_acquire(self.handle) != 0;
    }

    @[unsafe]
    pub fun release(self: *Self) {
        slang_rt_sem_release(self.handle);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if (self.handle as usize) != 0 {
            slang_rt_sem_drop(self.handle);
            self.handle = 0 as RawPtr;
        }
    }
}

@[coroutines(any)]
pub struct WaitGroup {
    handle: RawPtr;

    @[unsafe]
    pub fun new() -> Self {
        return WaitGroup.{ handle: slang_rt_wg_new() };
    }

    @[unsafe]
    pub fun add(self: *Self, delta: i64) {
        slang_rt_wg_add(self.handle, delta);
    }

    @[unsafe]
    pub fun done(self: *Self) {
        slang_rt_wg_done(self.handle);
    }

    @[unsafe]
    pub fun wait_all(self: *Self) {
        slang_rt_wg_wait(self.handle);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if (self.handle as usize) != 0 {
            slang_rt_wg_drop(self.handle);
            self.handle = 0 as RawPtr;
        }
    }
}
