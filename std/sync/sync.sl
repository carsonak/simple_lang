/// @file std/sync/sync.sl
/// @brief Atomic primitives and coroutine-aware Mutex, Semaphore, and WaitGroup.

import std.core;

@[intrinsic("atomic_load_i64")]
fun __sync_load_i64(p: *i64) -> i64;
@[intrinsic("atomic_store_i64")]
fun __sync_store_i64(p: *mut i64, v: i64);
@[intrinsic("atomic_add_i64")]
fun __sync_add_i64(p: *mut i64, v: i64) -> i64;
@[intrinsic("atomic_sub_i64")]
fun __sync_sub_i64(p: *mut i64, v: i64) -> i64;
@[intrinsic("atomic_cmpxchg_i64")]
fun __sync_cas_i64(p: *mut i64, expected: i64, desired: i64) -> bool;

@[intrinsic("atomic_load_u64")]
fun __sync_load_u64(p: *u64) -> u64;
@[intrinsic("atomic_store_u64")]
fun __sync_store_u64(p: *mut u64, v: u64);
@[intrinsic("atomic_add_u64")]
fun __sync_add_u64(p: *mut u64, v: u64) -> u64;

@[intrinsic("atomic_load_bool")]
fun __sync_load_bool(p: *u8) -> bool;
@[intrinsic("atomic_store_bool")]
fun __sync_store_bool(p: *mut u8, v: bool);
@[intrinsic("atomic_xchg_bool")]
fun __sync_xchg_bool(p: *mut u8, v: bool) -> bool;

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

pub struct AtomicI64 {
    val: i64;

    /// The value, writable by every holder of a `*Self`: atomic operations
    /// are what make sharing it safe.
    @[unsafe]
    fun cell(self: *Self) -> *mut i64 {
        return self.val.& as RawPtr as *mut i64;
    }

    pub fun new(initial: i64 = 0) -> Self {
        return AtomicI64.{ val: initial };
    }

    pub fun load(self: *Self) -> i64 {
        return __sync_load_i64(self.val.&);
    }

    @[unsafe]
    pub fun store(self: *Self, v: i64) {
        __sync_store_i64(self.cell(), v);
    }

    @[unsafe]
    pub fun fetch_add(self: *Self, delta: i64) -> i64 {
        return __sync_add_i64(self.cell(), delta);
    }

    @[unsafe]
    pub fun fetch_sub(self: *Self, delta: i64) -> i64 {
        return __sync_sub_i64(self.cell(), delta);
    }

    @[unsafe]
    pub fun compare_exchange(self: *Self, expected: i64, desired: i64) -> bool {
        return __sync_cas_i64(self.cell(), expected, desired);
    }
}

pub struct AtomicU64 {
    val: u64;

    /// The value, writable by every holder of a `*Self`: atomic operations
    /// are what make sharing it safe.
    @[unsafe]
    fun cell(self: *Self) -> *mut u64 {
        return self.val.& as RawPtr as *mut u64;
    }

    pub fun new(initial: u64 = 0) -> Self {
        return AtomicU64.{ val: initial };
    }

    pub fun load(self: *Self) -> u64 {
        return __sync_load_u64(self.val.&);
    }

    @[unsafe]
    pub fun store(self: *Self, v: u64) {
        __sync_store_u64(self.cell(), v);
    }

    @[unsafe]
    pub fun fetch_add(self: *Self, delta: u64) -> u64 {
        return __sync_add_u64(self.cell(), delta);
    }
}

pub struct AtomicBool {
    val: u8;

    /// The value, writable by every holder of a `*Self`: atomic operations
    /// are what make sharing it safe.
    @[unsafe]
    fun cell(self: *Self) -> *mut u8 {
        return self.val.& as RawPtr as *mut u8;
    }

    pub fun new(initial: bool = false) -> Self {
        return AtomicBool.{ val: if initial { yield 1; } else { yield 0; } };
    }

    pub fun load(self: *Self) -> bool {
        return __sync_load_bool(self.val.&);
    }

    @[unsafe]
    pub fun store(self: *Self, v: bool) {
        __sync_store_bool(self.cell(), v);
    }

    @[unsafe]
    pub fun swap(self: *Self, v: bool) -> bool {
        return __sync_xchg_bool(self.cell(), v);
    }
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
    pub fun new(permits: i64 = 1) -> Self {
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
