/// @file std/core/core.sl
/// @brief What the language itself relies on: Option, Result, Ordering, arenas, and the
/// interfaces of its operators.

extern "C" fun slang_rt_mem_alloc(size: i64, align: u64) -> RawPtr;
extern "C" fun slang_rt_mem_free(ptr: RawPtr);
extern "C" fun slang_rt_mem_copy(dst: RawPtr, src: RawPtr, n: i64);
extern "C" fun slang_rt_region_alloc(reg: RawPtr, size: u64, align: u64) -> RawPtr;
extern "C" fun slang_rt_region_gen(reg: RawPtr) -> u64;
extern "C" fun slang_rt_region_was_used() -> i32;
extern "C" fun slang_rt_region_free(reg: RawPtr, ptr: RawPtr, size: u64);
extern "C" fun slang_rt_region_realloc(reg: RawPtr, ptr: RawPtr, old_size: u64, new_size: u64, align: u64) -> RawPtr;
extern "C" fun slang_rt_mem_realloc(ptr: RawPtr, old_size: u64, new_size: i64, align: u64) -> RawPtr;
extern "C" fun slang_rt_check_gen(reg: RawPtr, expected_gen: u64);

/// Bytes that `count` values of a type take. More than a `usize` can say gives
/// the largest number, for which no memory is found (RT0003) in any build.
@[inline]
pub fun bytes_of![T](count: usize) -> usize {
    return count.checked_mul(size_of![T]()).unwrap_or(-1 as usize);
}

/// The larger of two sizes or alignments. What holds two kinds of values needs
/// the larger of their alignments.
pub fun larger(a: usize, b: usize) -> usize {
    return if a > b { yield a; } else { yield b; };
}

/// Stands for all regions at once in `relocate`, see `Arena.uses`. The compiler has the same number.
@[inline]
@[unsafe]
fun every_region() -> RawPtr {
    return -1 as usize as RawPtr;
}

/// `value` with all its memory on the heap, for a place that may outlive every region and that
/// another task may read.
@[unsafe]
pub fun out_of_regions![T](value: T) -> T {
    var kept = move value;
    if slang_rt_region_was_used() != 0 {
        relocate_in_place![T](kept.&mut as RawPtr, every_region(), 0 as RawPtr);
    }
    return kept;
}

/// Where a container keeps its memory: the region that was active when the
/// container was created, or the heap when there was none.
///
/// Region memory goes away with its region. The region's generation is recorded
/// so that using a container afterwards traps instead of reading freed memory.
@[coroutines(any)]
@[layout(C)]
pub struct Arena {
    reg: RawPtr;
    gen: u64;

    @[unsafe]
    pub fun current() -> Self {
        const r = active_region();
        return Arena.{ reg: r, gen: if (r as usize) == 0 { yield 0; } else { yield slang_rt_region_gen(r); } };
    }

    /// The arena of the region `r`; the heap when `r` is null.
    @[unsafe]
    pub fun of(r: RawPtr) -> Self {
        return Arena.{ reg: r, gen: if (r as usize) == 0 { yield 0; } else { yield slang_rt_region_gen(r); } };
    }

    /// Returns a copy, in this arena, of `bytes` bytes at `src`, aligned to `align`.
    @[unsafe]
    pub fun copy_in(self: *Self, src: RawPtr, bytes: usize, align: usize) -> RawPtr {
        const fresh = self.alloc(bytes, align);
        slang_rt_mem_copy(fresh, src, bytes as i64);
        return fresh;
    }

    @[unsafe]
    pub fun is_region(self: *Self) -> bool {
        return (self.reg as usize) != 0;
    }

    /// Whether its memory comes from the region `r`, or from any when `r` is `every_region()`;
    /// never when `r` is null.
    @[unsafe]
    pub fun uses(self: *Self, r: RawPtr) -> bool {
        return self.is_region() and (self.reg == r or r == every_region());
    }

    /// Whether this arena and `other` refer to the same region (or both the heap).
    @[unsafe]
    pub fun same_as(self: *Self, other: *Self) -> bool {
        return self.reg == other.reg and self.gen == other.gen;
    }

    /// Relocates a value at `slot` out of `from` into this arena when the two arenas differ.
    @[unsafe]
    pub fun relocate_from![T](self: *Self, slot: RawPtr, from: *Self) {
        if from.is_region() and not self.same_as(from) {
            relocate_in_place![T](slot, from.reg, self.reg);
        }
    }

    /// False once the region is gone, along with everything allocated from it.
    @[unsafe]
    pub fun is_live(self: *Self) -> bool {
        return not self.is_region() or slang_rt_region_gen(self.reg) == self.gen;
    }

    /// Traps when the region is gone.
    @[unsafe]
    pub fun check(self: *Self) {
        if self.is_region() {
            slang_rt_check_gen(self.reg, self.gen);
        }
    }

    /// Returns at least one byte. `align` is the `align_of` of what goes in: how
    /// much a type needs depends on the system, so there is no number for all.
    @[unsafe]
    pub fun alloc(self: *Self, bytes: usize, align: usize) -> RawPtr {
        const n = if bytes == 0 { yield 1; } else { yield bytes; };
        if self.is_region() {
            self.check();
            return slang_rt_region_alloc(self.reg, n as u64, align as u64);
        }
        return slang_rt_mem_alloc(n as i64, align as u64);
    }

    /// Gives back `bytes` bytes at `ptr` from `alloc`. A region keeps small
    /// blocks for its next allocations of that size and the rest until it ends.
    @[unsafe]
    pub fun free(self: *Self, ptr: RawPtr, bytes: usize) {
        if self.is_region() {
            slang_rt_region_free(self.reg, ptr, bytes as u64);
        } else {
            slang_rt_mem_free(ptr);
        }
    }

    /// Gives `ptr`, from `alloc` with `old_bytes` and `align`, room for
    /// `new_bytes`, keeping what it holds. It moves only when it cannot grow in
    /// place; the heap moves large blocks by their pages, without copying, unless
    /// `align` is more than all its blocks have.
    @[unsafe]
    pub fun realloc(self: *Self, ptr: RawPtr, old_bytes: usize, new_bytes: usize, align: usize) -> RawPtr {
        const n = if new_bytes == 0 { yield 1; } else { yield new_bytes; };
        if self.is_region() {
            self.check();
            return slang_rt_region_realloc(self.reg, ptr, old_bytes as u64, n as u64, align as u64);
        }
        return slang_rt_mem_realloc(ptr, old_bytes as u64, n as i64, align as u64);
    }
}

/// Capacity for at least `needed` elements. It at least doubles, so that adding
/// elements one by one copies each only a few times.
pub fun grown(cap: usize, needed: usize) -> usize {
    const twice = cap.checked_mul(2).unwrap_or(needed);
    return if twice < needed { yield needed; } else { yield twice; };
}

/// The helpers take the option by value: call them on a temporary, or write
/// `(move opt).unwrap_or(x)` for a variable whose payload owns something.
@[derive(Ord)]
pub enum Option![T] {
    None,
    Some(T),

    pub fun is_some(self: *Self) -> bool {
        return match self.* { Option.Some(_) => true, Option.None => false, };
    }

    pub fun is_none(self: *Self) -> bool {
        return not self.is_some();
    }

    /// Takes the value out of a field or variable and leaves `None` there.
    @[unsafe]
    pub fun take(self: *mut Self) -> Self {
        const at = self as RawPtr;
        const old = ptr_read![Self](at);
        ptr_write![Self](at, Option![T].None);
        return old;
    }

    /// For loops, which call it after `next` returned `Some`.
    @[unsafe]
    @[inline]
    fun unwrap_next(self: *mut Self) -> T {
        return match self.take() {
            Option.Some(v) => move v,
            Option.None => panic("no element"),
        };
    }

    pub fun unwrap_or(self: Self, fallback: T) -> T {
        return match move self { Option.Some(v) => move v, Option.None => move fallback, };
    }

    pub fun map![U](self: Self, f: fun(T) -> U) -> Option![U] {
        return match move self {
            Option.Some(v) => Option![U].Some(f(move v)),
            Option.None => Option![U].None,
        };
    }

    pub fun and_then![U](self: Self, f: fun(T) -> Option![U]) -> Option![U] {
        return match move self { Option.Some(v) => f(move v), Option.None => Option![U].None, };
    }

    pub fun ok_or![E](self: Self, err: E) -> Result![T, E] {
        return match move self {
            Option.Some(v) => Result![T, E].Ok(move v),
            Option.None => Result![T, E].Err(move err),
        };
    }
}

/// Like `Option`, the helpers other than `is_ok` and `is_err` take `self` by value.
pub enum Result![T, E] {
    Ok(T),
    Err(E),

    pub fun is_ok(self: *Self) -> bool {
        return match self.* { Result.Ok(_) => true, Result.Err(_) => false, };
    }

    pub fun is_err(self: *Self) -> bool {
        return not self.is_ok();
    }

    /// Drops the error.
    pub fun ok(self: Self) -> Option![T] {
        return match move self { Result.Ok(v) => Option![T].Some(move v), Result.Err(_) => Option![T].None, };
    }

    pub fun unwrap_or(self: Self, fallback: T) -> T {
        return match move self { Result.Ok(v) => move v, Result.Err(_) => move fallback, };
    }

    pub fun map_err![F](self: Self, f: fun(E) -> F) -> Result![T, F] {
        return match move self {
            Result.Ok(v) => Result![T, F].Ok(move v),
            Result.Err(e) => Result![T, F].Err(f(move e)),
        };
    }
}

pub enum Ordering {
    Less,
    Equal,
    Greater,
}

/// Orders two values, as `<=>` does.
pub fun compare![T: Ord](a: *T, b: *T) -> Ordering {
    return a.* <=> b.*;
}

/// Orders floats where each needs a place, as for sorting: by value, and every NaN
/// after all numbers.
pub fun compare_floats(a: *f64, b: *f64) -> Ordering {
    const a_is_nan = a.* != a.*;
    const b_is_nan = b.* != b.*;
    if a_is_nan or b_is_nan {
        return a_is_nan <=> b_is_nan;
    }
    return if a.* < b.* { yield Ordering.Less; } else if a.* > b.* { yield Ordering.Greater; } else { yield Ordering.Equal; };
}

pub interface Drop {
    fun drop(self: *mut Self);
}

/// Values that can make an independent copy of themselves on request.
pub interface Dup {
    fun dup(self: *Self) -> Self;
}

/// Elements that lie side by side and belong to nobody else: what `for x <- move a`
/// goes through for an array. Destroys those that are left.
pub struct Items![T] {
    at: RawPtr;
    pub left: usize;

    /// Takes over `count` values at `at`, which their owner then must not destroy.
    /// The memory has to stay for as long as this is used.
    @[unsafe]
    pub fun over(at: RawPtr, count: usize) -> Self {
        return Items![T].{ at: at, left: count };
    }

    @[unsafe]
    @[inline]
    pub fun next(self: *mut Self) -> Option![T] {
        if self.left == 0 {
            return Option![T].None;
        }
        const at = self.at;
        self.at = ptr_offset(at, size_of![T]());
        self.left -= 1;
        return Option![T].Some(ptr_read![T](at));
    }

    /// Moves what is left to `to`, where there must be room for it.
    @[unsafe]
    pub fun move_to(self: Self, to: RawPtr) {
        slang_rt_mem_copy(to, self.at, (self.left * size_of![T]()) as i64);
        forget(move self);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        for self.left > 0 {
            self.left -= 1;
            drop_in_place![T](ptr_offset(self.at, self.left * size_of![T]()));
        }
    }
}

pub interface Display {
    fun fmt(self: *Self, buf: *mut FmtBuf);
}

pub interface Repr {
    fun repr(self: *Self, buf: *mut FmtBuf);
}

pub struct ScopeGuard {
    cb: fun() -> ();
    active: bool;

    pub fun new(cb: fun() -> ()) -> Self {
        return ScopeGuard.{ cb: cb, active: true };
    }

    pub fun dismiss(self: *mut Self) {
        self.active = false;
    }

    pub fun drop(self: *mut Self) {
        if self.active {
            self.active = false;
            const f = self.cb;
            f();
        }
    }
}

pub fun guard(f: fun() -> ()) -> ScopeGuard {
    return ScopeGuard(f);
}
