/// @file std/sync/sync.sl
/// @brief Atomic primitives, and Mutex, RwLock, Semaphore, and WaitGroup, which let other
///        coroutines run while one waits.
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
@[suspends]
extern "C" fun slang_rt_mutex_lock(m: RawPtr, waits_since: i64) -> i64;
extern "C" fun slang_rt_mutex_try_lock(m: RawPtr) -> i32;
extern "C" fun slang_rt_mutex_try_lock_fast(m: RawPtr) -> i32;
extern "C" fun slang_rt_mutex_unlock(m: RawPtr);
extern "C" fun slang_rt_mutex_drop(m: RawPtr);

extern "C" fun slang_rt_rwlock_new() -> RawPtr;
@[suspends]
extern "C" fun slang_rt_rwlock_read(l: RawPtr);
extern "C" fun slang_rt_rwlock_try_read_fast(l: RawPtr) -> i32;
@[suspends]
extern "C" fun slang_rt_rwlock_write(l: RawPtr, waits_since: i64) -> i64;
extern "C" fun slang_rt_rwlock_try_write_fast(l: RawPtr) -> i32;
extern "C" fun slang_rt_rwlock_end_read(l: RawPtr);
extern "C" fun slang_rt_rwlock_end_write(l: RawPtr);
extern "C" fun slang_rt_rwlock_drop(l: RawPtr);

extern "C" fun slang_rt_sem_new(permits: i64) -> RawPtr;
@[suspends]
extern "C" fun slang_rt_sem_acquire(s: RawPtr, waits_since: i64) -> i64;
extern "C" fun slang_rt_sem_try_acquire(s: RawPtr) -> i32;
extern "C" fun slang_rt_sem_release(s: RawPtr);
extern "C" fun slang_rt_sem_drop(s: RawPtr);

extern "C" fun slang_rt_wg_new() -> RawPtr;
extern "C" fun slang_rt_wg_add(wg: RawPtr, delta: i64);
extern "C" fun slang_rt_wg_done(wg: RawPtr);
@[suspends]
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

    /// Writes the value now: `Atomic(5)`.
    pub fun fmt(self: *Self, buf: *mut core.FmtBuf) {
        buf.write_str(f"Atomic({self.load()})" as str);
    }

    pub fun repr(self: *Self, buf: *mut core.FmtBuf) {
        buf.write_str(f"{type_name![Atomic![T]]()}(initial: {self.load():r})" as str);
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

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if (self.handle as usize) != 0 {
            slang_rt_mutex_unlock(self.handle);
            self.handle = 0 as RawPtr;
        }
    }

    op deref(self: *Self) -> *T {
        return self.data_ptr as *T;
    }

    op deref_mut(self: *mut Self) -> *mut T {
        return self.data_ptr;
    }
}

@[cell]
@[coroutines(any)]
pub struct Mutex![T] {
    handle: RawPtr;
    value: T;

    @[unsafe]
    pub fun new(val: T) -> Self {
        return Mutex![T].{ handle: slang_rt_mutex_new(), value: core.out_of_regions(move val) };
    }

    /// Writes only the type, since the value belongs to who has the lock.
    pub fun fmt(self: *Self, buf: *mut core.FmtBuf) { buf.write_str(f"<{type_name![Mutex![T]]()}>" as str); }
    pub fun repr(self: *Self, buf: *mut core.FmtBuf) { self.fmt(buf); }

    /// Contended slow path, kept out of line so the uncontended fast path avoids coroutine frame
    /// allocation and worker-loop dispatch.
    @[noinline]
    @[unsafe]
    fun lock_slow(self: *Self) {
        // A coroutine that is running already may take it first; then wait again
        var waits_since = slang_rt_mutex_lock(self.handle, 0);
        for waits_since != 0 { waits_since = slang_rt_mutex_lock(self.handle, waits_since); }
    }

    /// Waits for the lock. Any number of holders of a `*Mutex` may call it;
    /// the guard is the only way to the value until it is destroyed.
    @[inline]
    @[unsafe]
    pub fun lock(self: *Self) -> MutexGuard![T] {
        if slang_rt_mutex_try_lock_fast(self.handle) == 0 {
            self.lock_slow();
        }
        return MutexGuard![T].{ handle: self.handle, data_ptr: self.value.& as RawPtr as *mut T };
    }

    /// Takes the lock if nobody has it.
    @[unsafe]
    pub fun try_lock(self: *Self) -> Option![MutexGuard![T]] {
        if slang_rt_mutex_try_lock(self.handle) == 0 {
            return Option![MutexGuard![T]].None;
        }
        return Option![MutexGuard![T]].Some(MutexGuard![T].{ handle: self.handle, data_ptr: self.value.& as RawPtr as *mut T });
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if (self.handle as usize) != 0 {
            slang_rt_mutex_drop(self.handle);
            self.handle = 0 as RawPtr;
        }
    }
}

/// Lends the value of a `RwLock` for reading until it is destroyed.
pub struct ReadGuard![T] {
    handle: RawPtr;
    data_ptr: *T;

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if (self.handle as usize) != 0 {
            slang_rt_rwlock_end_read(self.handle);
            self.handle = 0 as RawPtr;
        }
    }

    op deref(self: *Self) -> *T {
        return self.data_ptr;
    }
}

/// Lends the value of a `RwLock` for reading and writing until it is destroyed.
pub struct WriteGuard![T] {
    handle: RawPtr;
    data_ptr: *mut T;

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if (self.handle as usize) != 0 {
            slang_rt_rwlock_end_write(self.handle);
            self.handle = 0 as RawPtr;
        }
    }

    op deref(self: *Self) -> *T {
        return self.data_ptr as *T;
    }

    op deref_mut(self: *mut Self) -> *mut T {
        return self.data_ptr;
    }
}

/// A value that several coroutines may read at the same time, or one may change. A waiting
/// writer blocks new readers so readers cannot starve writers; when the lock becomes free, a
/// running writer may barge ahead of queued writers until the longest-waiting writer reaches
/// about a millisecond and receives the lock directly.
///
/// A coroutine that has a `ReadGuard` must not lock again before the guard is gone: with
/// a writer waiting in between it would wait for itself.
@[cell]
@[coroutines(any)]
pub struct RwLock![T] {
    handle: RawPtr;
    value: T;

    @[unsafe]
    pub fun new(val: T) -> Self {
        return RwLock![T].{ handle: slang_rt_rwlock_new(), value: core.out_of_regions(move val) };
    }

    /// Writes only the type, since the value belongs to who has the lock.
    pub fun fmt(self: *Self, buf: *mut core.FmtBuf) { buf.write_str(f"<{type_name![RwLock![T]]()}>" as str); }
    pub fun repr(self: *Self, buf: *mut core.FmtBuf) { self.fmt(buf); }

    @[noinline]
    @[unsafe]
    fun read_slow(self: *Self) {
        slang_rt_rwlock_read(self.handle);
    }

    /// Waits until nobody writes (and no writer is waiting).
    @[inline]
    @[unsafe]
    pub fun read(self: *Self) -> ReadGuard![T] {
        if slang_rt_rwlock_try_read_fast(self.handle) == 0 {
            self.read_slow();
        }
        return ReadGuard![T].{ handle: self.handle, data_ptr: self.value.& };
    }

    @[noinline]
    @[unsafe]
    fun write_slow(self: *Self) {
        var waits_since = slang_rt_rwlock_write(self.handle, 0);
        for waits_since != 0 { waits_since = slang_rt_rwlock_write(self.handle, waits_since); }
    }

    /// Waits until nobody else reads or writes.
    @[inline]
    @[unsafe]
    pub fun write(self: *Self) -> WriteGuard![T] {
        if slang_rt_rwlock_try_write_fast(self.handle) == 0 {
            self.write_slow();
        }
        return WriteGuard![T].{ handle: self.handle, data_ptr: self.value.& as RawPtr as *mut T };
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if (self.handle as usize) != 0 {
            slang_rt_rwlock_drop(self.handle);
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

    /// Writes only the type.
    pub fun fmt(self: *Self, buf: *mut core.FmtBuf) { buf.write_str(f"<{type_name![Semaphore]()}>" as str); }
    pub fun repr(self: *Self, buf: *mut core.FmtBuf) { self.fmt(buf); }

    @[noinline]
    @[unsafe]
    fun acquire_slow(self: *Self) {
        var waits_since = slang_rt_sem_acquire(self.handle, 0);
        for waits_since != 0 { waits_since = slang_rt_sem_acquire(self.handle, waits_since); }
    }

    /// Takes a permit, waiting if none is free. A running coroutine may barge ahead of a woken
    /// waiter until the longest-waiting coroutine reaches about a millisecond.
    @[inline]
    @[unsafe]
    pub fun acquire(self: *Self) {
        if slang_rt_sem_try_acquire(self.handle) == 0 {
            self.acquire_slow();
        }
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

    /// Writes only the type.
    pub fun fmt(self: *Self, buf: *mut core.FmtBuf) { buf.write_str(f"<{type_name![WaitGroup]()}>" as str); }
    pub fun repr(self: *Self, buf: *mut core.FmtBuf) { self.fmt(buf); }

    @[unsafe]
    pub fun add(self: *Self, delta: i64) {
        slang_rt_wg_add(self.handle, delta);
    }

    @[unsafe]
    pub fun done(self: *Self) {
        slang_rt_wg_done(self.handle);
    }

    /// Waits until as much was done as was added.
    @[unsafe]
    pub fun wait(self: *Self) {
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
