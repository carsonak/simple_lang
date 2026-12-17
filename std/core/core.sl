/// @file std/core/core.sl
/// @brief Core interfaces, Option/Result, ScopeGuard, Hasher, and Rc/Arc.

extern "C" fun slang_rt_mem_alloc(size: i64) -> RawPtr;
extern "C" fun slang_rt_mem_free(ptr: RawPtr);
extern "C" fun slang_rt_mem_copy(dst: RawPtr, src: RawPtr, n: i64);
extern "C" fun slang_rt_region_alloc(reg: RawPtr, size: usize, align: usize) -> RawPtr;
extern "C" fun slang_rt_region_gen(reg: RawPtr) -> u64;
extern "C" fun slang_rt_region_free(reg: RawPtr, ptr: RawPtr, size: usize);
extern "C" fun slang_rt_check_gen(reg: RawPtr, expected_gen: u64);
extern "C" fun slang_rt_string_grow(text: *mut String, min_cap: usize);
extern "C" fun slang_rt_panic(code: RawPtr, message: RawPtr);
extern "C" fun slang_rt_object_size(table: RawPtr) -> usize;
extern "C" fun slang_rt_object_drop(table: RawPtr, value: RawPtr);
extern "C" fun slang_rt_object_relocate(table: RawPtr, value: RawPtr, from: RawPtr, to: RawPtr);
extern "C" fun slang_rt_hash_seed() -> u64;
extern "C" fun slang_rt_hash_bytes(start: u64, ptr: RawPtr, len: i64) -> u64;

@[intrinsic("atomic_load")]
fun __core_atomic_load(p: *i64) -> i64;
@[intrinsic("atomic_add")]
fun __core_atomic_add(p: *mut i64, v: i64) -> i64;
@[intrinsic("atomic_sub")]
fun __core_atomic_sub(p: *mut i64, v: i64) -> i64;

/// Bytes that `count` values of a type take. More than a `usize` can say gives
/// the largest number, for which no memory is found (RT0003) in any build.
@[inline]
pub fun bytes_of![T](count: usize) -> usize {
    return count.checked_mul(size_of![T]()).unwrap_or(-1 as usize);
}

/// Where a container keeps its memory: the region that was active when the
/// container was created, or the heap when there was none.
///
/// Region memory goes away with its region. The region's generation is recorded
/// so that using a container afterwards traps instead of reading freed memory.
@[coroutines(any)]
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

    /// Returns a copy, in this arena, of `bytes` bytes at `src`.
    @[unsafe]
    pub fun copy_in(self: *Self, src: RawPtr, bytes: usize) -> RawPtr {
        const fresh = self.alloc(bytes);
        slang_rt_mem_copy(fresh, src, bytes as i64);
        return fresh;
    }

    @[unsafe]
    pub fun is_region(self: *Self) -> bool {
        return (self.reg as usize) != 0;
    }

    /// Whether its memory comes from the region `r`; never when `r` is null.
    @[unsafe]
    pub fun uses(self: *Self, r: RawPtr) -> bool {
        return self.is_region() and self.reg == r;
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

    /// Returns at least one byte, aligned for any type.
    @[unsafe]
    pub fun alloc(self: *Self, bytes: usize) -> RawPtr {
        const n = if bytes == 0 { yield 1; } else { yield bytes; };
        if self.is_region() {
            self.check();
            return slang_rt_region_alloc(self.reg, n, 16);
        }
        return slang_rt_mem_alloc(n as i64);
    }

    /// Gives back `bytes` bytes at `ptr` from `alloc`. A region keeps small
    /// blocks for its next allocations of that size and the rest until it ends.
    @[unsafe]
    pub fun free(self: *Self, ptr: RawPtr, bytes: usize) {
        if self.is_region() {
            slang_rt_region_free(self.reg, ptr, bytes);
        } else {
            slang_rt_mem_free(ptr);
        }
    }
}

/// Capacity for at least `needed` elements. It at least doubles, so that adding
/// elements one by one copies each only a few times.
pub fun grown(cap: usize, needed: usize) -> usize {
    const twice = cap.checked_mul(2).unwrap_or(needed);
    return if twice < needed { yield needed; } else { yield twice; };
}

/// Text that owns its bytes and can grow. They are always valid UTF-8.
///
/// `String(text)` copies `text`, `f"..."` makes one, and either is lent wherever
/// a `str` is wanted. It takes no memory while it is empty.
@[coroutines(any)]
pub struct String {
    data: RawPtr;
    length: usize;
    cap: usize;
    arena: Arena;

    @[unsafe]
    pub fun new(cap: usize = 0) -> Self {
        const arena = Arena.current@(region: active_region())();
        return String.{
            data: if cap == 0 { yield 0 as RawPtr; } else { yield arena.alloc(cap); },
            length: 0,
            cap: cap,
            arena: arena,
        };
    }

    /// What `String(text)` calls.
    @[unsafe]
    fun of(text: str) -> Self {
        var s = String@(region: active_region())(cap: text.len());
        s.append(str_ptr(text), text.len());
        return s;
    }

    /// Moves the text out of the region `from`, which is about to end, into `to`.
    @[unsafe]
    fun relocate(self: *mut Self, from: RawPtr, to: RawPtr) {
        if self.arena.uses(from) {
            const dest = Arena.of(to);
            if self.cap > 0 {
                self.data = dest.copy_in(self.data, self.cap);
            }
            self.arena = dest;
        }
    }

    /// Number of bytes.
    pub fun len(self: *Self) -> usize {
        return self.length;
    }

    /// Number of bytes it can hold without taking more memory.
    pub fun cap(self: *Self) -> usize {
        return self.cap;
    }

    pub fun is_empty(self: *Self) -> bool {
        return self.length == 0;
    }

    @[inline]
    @[unsafe]
    pub fun as_str(self: *Self) -> str {
        self.arena.check();
        return str_from_raw(self.data, self.length);
    }

    @[inline]
    op borrow(self: *Self) -> str {
        return self.as_str();
    }

    op [..](self: *Self, from: usize, to: usize) -> str {
        return self.as_str()[from..to];
    }

    pub fun as_bytes(self: *Self) -> []u8 {
        return self.as_str().as_bytes();
    }

    /// Takes memory for at least `min_cap` bytes in all.
    pub fun reserve(self: *mut Self, min_cap: usize) {
        self.arena.check();
        if min_cap > self.cap {
            self.grow(min_cap);
        }
    }

    @[unsafe]
    fun grow(self: *mut Self, min_cap: usize) {
        slang_rt_string_grow(self, min_cap);
    }

    /// Returns the place for `count` more bytes, and counts them in. The caller
    /// must write them all.
    @[inline]
    @[unsafe]
    fun extend(self: *mut Self, count: usize) -> RawPtr {
        self.arena.check();
        const start = self.length;
        if count > self.cap - start {
            self.grow(start.checked_add(count).unwrap_or(-1 as usize));
        }
        self.length = start + count;
        return ptr_offset(self.data, start);
    }

    @[inline]
    @[unsafe]
    fun append(self: *mut Self, bytes: RawPtr, count: usize) {
        if count > 0 {
            slang_rt_mem_copy(self.extend(count), bytes, count as i64);
        }
    }

    @[inline]
    @[unsafe]
    pub fun push_str(self: *mut Self, text: str) {
        self.append(str_ptr(text), text.len());
    }

    @[unsafe]
    pub fun push_char(self: *mut Self, c: char) {
        const code = c as u32;
        if code < 0x80 {
            ptr_write![u8](self.extend(1), code as u8);
            return;
        }
        // The first byte tells how many follow; those hold 6 bits each.
        var follow: usize = 1;
        if code >= 0x800 { follow += 1; }
        if code >= 0x10000 { follow += 1; }
        const mark = (0xFF00 as u32 >> (follow + 1) as u32) & 0xFF;
        const start = self.extend(follow + 1);
        ptr_write![u8](start, (mark | (code >> (6 * follow as u32))) as u8);
        for var i: usize = 1; i <= follow; i += 1 {
            const bits = (code >> (6 * (follow - i) as u32)) & 0x3F;
            ptr_write![u8](ptr_offset(start, i), (0x80 | bits) as u8);
        }
    }

    /// Empties it, and keeps the memory.
    pub fun clear(self: *mut Self) {
        self.length = 0;
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        if not self.arena.is_region() {
            slang_rt_mem_free(self.data);
        }
    }
}

/// Where `fmt` and `repr` write a value.
pub struct FmtBuf {
    // The runtime takes the buffer for this field, so it stays the only one.
    text: String;

    pub fun write_str(self: *mut Self, text: str) {
        self.text.push_str(text);
    }

    pub fun write_char(self: *mut Self, c: char) {
        self.text.push_char(c);
    }

    fun write_i64(self: *mut Self, value: i64) {
        if value < 0 {
            self.text.push_str("-");
            // The distance from zero, which an `i64` cannot always hold.
            self.write_u64((0 as u64).wrapping_sub(value as u64));
        } else {
            self.write_u64(value as u64);
        }
    }

    @[unsafe]
    fun write_u64(self: *mut Self, value: u64) {
        var digits: usize = 1;
        var rest = value;
        for rest >= 10000 {
            rest /= 10000;
            digits += 4;
        }
        for rest >= 10 {
            rest /= 10;
            digits += 1;
        }
        const start = self.text.extend(digits);
        rest = value;
        // Two at a time, from the last one on.
        for digits > 2 {
            digits -= 2;
            const pair = rest % 100;
            rest /= 100;
            ptr_write![u8](ptr_offset(start, digits), (48 + pair / 10) as u8);
            ptr_write![u8](ptr_offset(start, digits + 1), (48 + pair % 10) as u8);
        }
        if digits == 2 {
            ptr_write![u8](start, (48 + rest / 10) as u8);
        }
        ptr_write![u8](ptr_offset(start, digits - 1), (48 + rest % 10) as u8);
    }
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
    return if a.* < b.* { yield Ordering.Less; } elif a.* > b.* { yield Ordering.Greater; } else { yield Ordering.Equal; };
}

pub interface Drop {
    fun drop(self: *mut Self);
}

/// Turns values into one number, for hash maps. An `op hash` gives it the parts
/// that make two values equal: `h.add(self.name.&);`.
///
/// The numbers differ from one run of a program to the next, so they are nothing
/// to store.
pub struct Hasher {
    state: u64;

    @[unsafe]
    pub fun new() -> Self {
        return Hasher.{ state: slang_rt_hash_seed() };
    }

    /// Continues from `state`, the seed of a map.
    @[inline]
    fun from_seed(state: u64) -> Self {
        return Hasher.{ state: state };
    }

    @[inline]
    pub fun add![T: Hash](self: *mut Self, value: *T) {
        __core_key_hash(value, self);
    }

    pub fun finish(self: *Self) -> u64 {
        return self.state;
    }

    @[inline]
    fun write_u64(self: *mut Self, v: u64) {
        // Multiplying carries changes upwards only; the high half goes back down,
        // so that keys sharing their low bits do not share a slot.
        const h = (self.state ^ v).wrapping_mul(0x9E3779B97F4A7C15);
        self.state = h ^ (h >> 32);
    }

    @[unsafe]
    fun write_bytes(self: *mut Self, bytes: []u8) {
        const h = slang_rt_hash_bytes(self.state, slice_ptr(bytes), bytes.len() as i64);
        self.state = h;
        self.write_u64(bytes.len() as u64);
    }
}

/// How a key of type `K` is given to a lookup such as `map.get(key)`, which only
/// looks at it: as it is when it can be copied, as `str` for a `String` (what
/// `op borrow` returns), and as `*K` for any other.
pub type Lent![K] = K;

@[intrinsic("key_hash")]
fun __core_key_hash![Q](key: *Q, h: *mut Hasher);
@[intrinsic("key_same")]
fun __core_key_same![K, Q](key: *K, wanted: *Q) -> bool;
@[intrinsic("key_lend")]
fun __core_key_lend![K](key: *K) -> Lent![K];

/// Lends a key to a lookup, in functions that work for any `K`.
@[inline]
pub fun lent![K](key: *K) -> Lent![K] {
    return __core_key_lend(key);
}

/// Hash of a `K`, or of a `Lent![K]`, which is the same. For containers.
@[inline]
pub fun hash_of_key![Q](key: *Q, seed: u64) -> u64 {
    var h = Hasher.from_seed(seed);
    __core_key_hash(key, h.&mut);
    return h.finish();
}

/// Whether `key` is the one that is looked for, a `K` or a `Lent![K]`. For
/// containers.
@[inline]
pub fun is_same_key![K, Q](key: *K, wanted: *Q) -> bool {
    return __core_key_same(key, wanted);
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

pub struct FnvHasher {
    state: u64;

    pub fun new() -> Self {
        return FnvHasher.{ state: 14695981039346656037 };
    }

    pub fun write_bytes(self: *mut Self, bytes: []u8) {
        const n = bytes.len();
        for var i: usize = 0; i < n; i += 1 {
            self.state = self.state ^ (bytes[i] as u64);
            self.state = self.state.wrapping_mul(1099511628211);
        }
    }

    pub fun write_u64(self: *mut Self, v: u64) {
        self.state = self.state ^ v;
        self.state = self.state.wrapping_mul(1099511628211);
    }

    pub fun finish(self: *Self) -> u64 {
        return self.state;
    }
}

pub fun fnv1a_bytes(bytes: []u8) -> u64 {
    var h = FnvHasher();
    h.write_bytes(bytes);
    return h.finish();
}

pub fun fnv1a_str(s: str) -> u64 {
    return fnv1a_bytes(s.as_bytes());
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

/// A value that can be changed through a shared pointer (`*Cell![T]`).
/// It never lends what it holds, so any number of `*Cell` may exist while it
/// changes. `get` copies the value out, if it can be copied; `replace` works for
/// every type. A Cell belongs to one coroutine.
@[cell]
@[coroutines(one)]
pub struct Cell![T] {
    value: T;

    pub fun new(value: T) -> Self {
        return Cell![T].{ value: move value };
    }

    /// Replaces the value; the old one is destroyed.
    @[unsafe]
    pub fun set(self: *Self, value: T) {
        const old = self.replace(move value);
    }

    /// Puts `value` in place of the value and returns the old one.
    @[unsafe]
    pub fun replace(self: *Self, value: T) -> T {
        const at = self.value.& as RawPtr;
        const old = ptr_read![T](at);
        ptr_write![T](at, move value);
        return old;
    }
}

/// Returns a copy of the value.
pub fun Cell![T: Copy].get(self: *Self) -> T {
    return self.value;
}

/// A value that can be lent through a shared pointer (`*RefCell![T]`), with
/// the lending checked while the program runs: any number of `borrow()`
/// guards, or one `borrow_mut()` guard, at a time. Breaking that stops the
/// program (RT0013). Suits lists of neighbours in a graph
/// (`RefCell![Vec![*Node]]`). A RefCell belongs to one coroutine.
@[cell]
@[coroutines(one)]
pub struct RefCell![T] {
    value: T;
    /// Readers lent, or -1 while lent to a writer.
    state: Cell![i64];

    pub fun new(value: T) -> Self {
        return RefCell![T].{ value: move value, state: Cell(0) };
    }

    @[unsafe]
    pub fun borrow(self: *Self) -> Ref![T] {
        const s = self.state.get();
        if s < 0 {
            slang_rt_panic(slice_ptr("RT0013"), slice_ptr("RefCell lent for reading while lent for writing"));
        }
        self.state.set(s + 1);
        return Ref![T].{ value: self.value.&, state: self.state.& };
    }

    @[unsafe]
    pub fun borrow_mut(self: *Self) -> RefMut![T] {
        if self.state.get() != 0 {
            slang_rt_panic(slice_ptr("RT0013"), slice_ptr("RefCell lent for writing while already lent"));
        }
        self.state.set(-1);
        return RefMut![T].{ value: self.value.& as RawPtr as *mut T, state: self.state.& };
    }
}

/// Reading guard of a RefCell.
pub struct Ref![T] {
    value: *T;
    state: *Cell![i64];

    op deref(self: *Self) -> *T {
        return self.value;
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        self.state.set(self.state.get() - 1);
    }
}

/// Writing guard of a RefCell.
pub struct RefMut![T] {
    value: *mut T;
    state: *Cell![i64];

    op deref(self: *Self) -> *T {
        return self.value as *T;
    }

    op deref_mut(self: *mut Self) -> *mut T {
        return self.value;
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        self.state.set(0);
    }
}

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
        const mem = arena.alloc(size_of![T]());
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
            self.raw = dest.copy_in(self.raw, size_of![T]());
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
            self.raw = dest.copy_in(self.raw, slang_rt_object_size(self.table));
            self.arena = dest;
        }
        slang_rt_object_relocate(self.table, self.raw, from, to);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        // A value in a region that is gone is gone as well.
        if (self.raw as usize) != 0 and self.arena.is_live() {
            slang_rt_object_drop(self.table, self.raw);
            self.arena.free(self.raw, slang_rt_object_size(self.table));
        }
        self.raw = 0 as RawPtr;
    }
}

pub struct Rc![T] {
    raw: RawPtr;

    @[unsafe]
    pub fun new(val: T) -> Self {
        const elem_sz = size_of![T]();
        const mem = slang_rt_mem_alloc((8 + elem_sz) as i64);
        ptr_write![i64](mem, 1);
        const val_ptr = ptr_offset(mem, 8);
        ptr_write![T](val_ptr, move val);
        return Rc![T].{ raw: mem };
    }

    @[unsafe]
    pub fun clone(self: *Self) -> Self {
        const rc = ptr_read![i64](self.raw);
        ptr_write![i64](self.raw, rc + 1);
        return Rc![T].{ raw: self.raw };
    }

    @[unsafe]
    op deref(self: *Self) -> *T {
        return ptr_offset(self.raw, 8) as *T;
    }

    @[unsafe]
    pub fun strong_count(self: *Self) -> i64 {
        return ptr_read![i64](self.raw);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        const rc = ptr_read![i64](self.raw);
        if rc <= 1 {
            drop_in_place![T](ptr_offset(self.raw, 8));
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

@[coroutines(any)]
pub struct Arc![T] {
    raw: RawPtr;

    @[unsafe]
    pub fun new(val: T) -> Self {
        const elem_sz = size_of![T]();
        const mem = slang_rt_mem_alloc((8 + elem_sz) as i64);
        ptr_write![i64](mem, 1);
        const val_ptr = ptr_offset(mem, 8);
        ptr_write![T](val_ptr, move val);
        return Arc![T].{ raw: mem };
    }

    @[unsafe]
    pub fun clone(self: *Self) -> Self {
        _ = __core_atomic_add(self.raw as *mut i64, 1);
        return Arc![T].{ raw: self.raw };
    }

    @[unsafe]
    op deref(self: *Self) -> *T {
        return ptr_offset(self.raw, 8) as *T;
    }

    @[unsafe]
    pub fun strong_count(self: *Self) -> i64 {
        return __core_atomic_load(self.raw as *i64);
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        const prev = __core_atomic_sub(self.raw as *mut i64, 1);
        if prev <= 1 {
            drop_in_place![T](ptr_offset(self.raw, 8));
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
