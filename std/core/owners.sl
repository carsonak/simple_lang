/// Pointers that own what they point to: `Owned`, `Rc` and `Arc`.

extern "C" fun slang_rt_mem_alloc(size: i64, align: u64) -> RawPtr;
extern "C" fun slang_rt_mem_free(ptr: RawPtr);
extern "C" fun slang_rt_object_size(table: RawPtr) -> u64;
extern "C" fun slang_rt_object_align(table: RawPtr) -> u64;
extern "C" fun slang_rt_object_drop(table: RawPtr, value: RawPtr);
extern "C" fun slang_rt_object_relocate(table: RawPtr, value: RawPtr, from: RawPtr, to: RawPtr);

/// A value behind a pointer that owns it: one owner, moved in O(1), destroyed
/// with its owner. Recursive types use it (`left: Option![Owned![Node]]`),
/// since they cannot hold themselves by value. Made directly in a region
/// block, it lives in that region; elsewhere it uses the heap.
@[coroutines(any)]
pub struct Owned![T] {
    raw: RawPtr;
    arena: Arena;

    @[unsafe]
    pub fun new(val: T) -> Self {
        const arena = Arena.current@(region: active_region())();
        const mem = arena.alloc(size_of![T](), align_of![T]());
        ptr_write![T](mem, move val);
        return Owned![T].{ raw: mem, arena: arena };
    }

    @[unsafe]
    op deref(self: *Self) -> *T {
        self.arena.check();
        return self.raw as *T;
    }

    @[unsafe]
    op deref_mut(self: *mut Self) -> *mut T {
        self.arena.check();
        return self.raw as *mut T;
    }

    /// Puts `val` in place of the value and returns the old one.
    @[unsafe]
    pub fun replace(self: *mut Self, val: T) -> T {
        self.arena.check();
        const old = ptr_read![T](self.raw);
        ptr_write![T](self.raw, move val);
        return old;
    }

    /// Moves what lives in the region `from`, which is about to end, into `to`.
    @[unsafe]
    fun relocate(self: *mut Self, from: RawPtr, to: RawPtr) {
        if self.arena.uses(from) {
            const dest = Arena.of(to);
            self.raw = dest.copy_in(self.raw, size_of![T](), align_of![T]());
            self.arena = dest;
        }
        relocate_in_place![T](self.raw, from, to);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        // A value in a region that is gone is gone as well.
        if (self.raw as usize) != 0 and self.arena.is_live() {
            drop_in_place![T](self.raw);
            self.arena.free(self.raw, size_of![T]());
        }
        self.raw = 0 as RawPtr;
    }
}

op Owned![T: Eq].==(self: *Self, other: *Self) -> bool {
    return self.*.* == other.*.*;
}

op Owned![T: Ord].<=>(self: *Self, other: *Self) -> Ordering {
    return self.*.* <=> other.*.*;
}

op Owned![T: Hash].hash(self: *Self, h: *mut Hasher) {
    h.add(self.*.*.&);
}

fits Dup for Owned![T: Dup] {
    @[unsafe]
    fun dup(self: *Self) -> Self {
        return Owned![T](self.*.*.dup());
    }
}

/// What `Owned![T]` is when `T` is an interface: the value's own type is gone, and
/// the table says how to destroy it. The address and the table lie in memory as in
/// a `*T`.
@[coroutines(any)]
struct OwnedObject![T] {
    raw: RawPtr;
    table: RawPtr;
    arena: Arena;

    @[unsafe]
    op deref(self: *Self) -> *T {
        self.arena.check();
        return ptr_read![*T](self.raw.& as RawPtr);
    }

    @[unsafe]
    op deref_mut(self: *mut Self) -> *mut T {
        self.arena.check();
        return ptr_read![*mut T](self.raw.& as RawPtr);
    }

    /// Moves what lives in the region `from`, which is about to end, into `to`.
    @[unsafe]
    fun relocate(self: *mut Self, from: RawPtr, to: RawPtr) {
        if self.arena.uses(from) {
            const dest = Arena.of(to);
            self.raw = dest.copy_in(self.raw, slang_rt_object_size(self.table) as usize,
                                    slang_rt_object_align(self.table) as usize);
            self.arena = dest;
        }
        slang_rt_object_relocate(self.table, self.raw, from, to);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        // A value in a region that is gone is gone as well.
        if (self.raw as usize) != 0 and self.arena.is_live() {
            slang_rt_object_drop(self.table, self.raw);
            self.arena.free(self.raw, slang_rt_object_size(self.table) as usize);
        }
        self.raw = 0 as RawPtr;
    }
}

/// Where the value starts in the block of an `Rc` or `Arc`: at the first multiple of its alignment
/// behind the counter.
fun value_start![T]() -> usize {
    return larger(align_of![T](), size_of![i64]());
}

/// Makes such a block, with one owner.
@[unsafe]
fun shared_block![T](val: T) -> RawPtr {
    const block = slang_rt_mem_alloc((value_start![T]() + size_of![T]()) as i64,
                                     larger(align_of![T](), align_of![i64]()) as u64);
    ptr_write![i64](block, 1);
    ptr_write![T](ptr_offset(block, value_start![T]()), move val);
    return block;
}

pub struct Rc![T] {
    raw: RawPtr;

    @[unsafe]
    pub fun new(val: T) -> Self {
        return Rc![T].{ raw: shared_block![T](move val) };
    }

    @[unsafe]
    op deref(self: *Self) -> *T {
        return ptr_offset(self.raw, value_start![T]()) as *T;
    }

    @[unsafe]
    pub fun strong_count(self: *Self) -> i64 {
        return ptr_read![i64](self.raw);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        const rc = ptr_read![i64](self.raw);
        if rc <= 1 {
            drop_in_place![T](ptr_offset(self.raw, value_start![T]()));
            slang_rt_mem_free(self.raw);
        } else {
            ptr_write![i64](self.raw, rc - 1);
        }
    }
}

op Rc![T: Eq].==(self: *Self, other: *Self) -> bool {
    return self.*.* == other.*.*;
}

op Rc![T: Ord].<=>(self: *Self, other: *Self) -> Ordering {
    return self.*.* <=> other.*.*;
}

op Rc![T: Hash].hash(self: *Self, h: *mut Hasher) {
    h.add(self.*.*.&);
}

fits Dup for Rc![T] {
    @[unsafe]
    fun dup(self: *Self) -> Self {
        const rc = ptr_read![i64](self.raw);
        ptr_write![i64](self.raw, rc + 1);
        return Rc![T].{ raw: self.raw };
    }
}

@[coroutines(any)]
pub struct Arc![T] {
    raw: RawPtr;

    @[unsafe]
    pub fun new(val: T) -> Self {
        return Arc![T].{ raw: shared_block![T](move val) };
    }

    @[unsafe]
    op deref(self: *Self) -> *T {
        return ptr_offset(self.raw, value_start![T]()) as *T;
    }

    @[unsafe]
    pub fun strong_count(self: *Self) -> i64 {
        return __core_atomic_load(self.raw as *i64);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        const prev = __core_atomic_sub(self.raw as *mut i64, 1);
        if prev <= 1 {
            drop_in_place![T](ptr_offset(self.raw, value_start![T]()));
            slang_rt_mem_free(self.raw);
        }
    }
}

op Arc![T: Eq].==(self: *Self, other: *Self) -> bool {
    return self.*.* == other.*.*;
}

op Arc![T: Ord].<=>(self: *Self, other: *Self) -> Ordering {
    return self.*.* <=> other.*.*;
}

op Arc![T: Hash].hash(self: *Self, h: *mut Hasher) {
    h.add(self.*.*.&);
}

fits Dup for Arc![T] {
    @[unsafe]
    fun dup(self: *Self) -> Self {
        _ = __core_atomic_add(self.raw as *mut i64, 1);
        return Arc![T].{ raw: self.raw };
    }
}
