/// @file std/sync/arc.sl
/// @brief `Arc`, a value with several owners in different coroutines.

import std.core;

extern "C" fun slang_rt_mem_alloc(size: i64, align: u64) -> RawPtr;
extern "C" fun slang_rt_mem_free(ptr: RawPtr);

/// What the owners of an `Arc` share.
struct ArcBlock![T] {
    owners: Atomic![i64];
    value: T;
}

/// A value with several owners in any coroutines: each `dup` makes another owner, and the last one
/// destroys the value. The value can only be read through it; put a `Mutex` or an `Atomic` inside
/// to change what several coroutines share. A cycle of owners is never destroyed.
///
/// ```slang run
/// import std.sync;
///
/// fun add(total: sync.Arc![sync.Mutex![i64]], n: i64) {
///     var held = total.lock();
///     held.* += n;
/// }
///
/// fun main() {
///     const total = sync.Arc(sync.Mutex(0));
///     const a = cor add(total.dup(), 2);
///     const b = cor add(total.dup(), 3);
///     wait a;
///     wait b;
///     println(f"{total.lock().*}, {total.strong_count()} owner");
/// }
/// ```
///
/// ```text output
/// 5, 1 owner
/// ```
@[coroutines(any)]
pub struct Arc![T] {
    raw: RawPtr;

    @[unsafe]
    pub fun new(val: T) -> Self {
        const raw = slang_rt_mem_alloc(size_of![ArcBlock![T]]() as i64,
                                       align_of![ArcBlock![T]]() as u64);
        const block = raw as *mut ArcBlock![T];
        // One field at a time: LLVM follows that better than a whole struct.
        ptr_write![Atomic![i64]](block.owners.& as RawPtr, Atomic![i64](initial: 1));
        ptr_write![T](block.value.& as RawPtr, core.out_of_regions(move val));
        return Arc![T].{ raw: raw };
    }

    @[unsafe]
    fun block(self: *Self) -> *ArcBlock![T] {
        return self.raw as *ArcBlock![T];
    }

    @[unsafe]
    op deref(self: *Self) -> *T {
        return self.block().value.&;
    }

    /// Writes the call that makes an equal one.
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{type_name![Arc![T]]()}({self.*.*:r})" as str);
    }

    /// How many owners there are now. Other coroutines may change that at any moment.
    @[unsafe]
    pub fun strong_count(self: *Self) -> i64 {
        return self.block().owners.load();
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        const block = self.block();
        if block.owners.fetch_sub(1) == 1 {
            drop_in_place![T](block.value.& as RawPtr);
            slang_rt_mem_free(self.raw);
        }
    }
}

op Arc![T: Eq].==(self: *Self, other: *Self) -> bool {
    return self.*.* == other.*.*;
}

op Arc![T: Ord].<=>(self: *Self, other: *Self) -> core.Ordering {
    return self.*.* <=> other.*.*;
}

op Arc![T: Hash].hash(self: *Self, h: *mut core.Hasher) {
    h.add(self.*.*.&);
}

fits core.Dup for Arc![T] {
    @[unsafe]
    fun dup(self: *Self) -> Self {
        _ = self.block().owners.fetch_add(1);
        return Arc![T].{ raw: self.raw };
    }
}
