/// Sorting of slices, and with them of arrays and `Vec`: `sort(v[..])`.
///
/// Stable sorts (`sort`, `sort_by`, `sort_by_key`) keep equal elements in the order
/// they had; unstable ones (`sort_unstable*`) may not, and are usually faster for
/// numbers. Every sort compares O(n log n) times at
/// most; the stable ones take n/2 elements of extra memory, the unstable ones none.

import std.core;

extern "C" fun slang_rt_mem_move(dst: RawPtr, src: RawPtr, n: i64);

/// Below this length insertion sort is faster than anything else.
const SMALL: usize = 20;
/// Runs shorter than this are made this long with insertion sort before merging.
const MIN_RUN: usize = 32;
/// Most runs waiting to be merged: one per bit of a length, and one more.
const MAX_PENDING: usize = 66;

/// Says whether one element comes before another; how the sorts compare.
interface Before![T] {
    fun before(self: *Self, a: *T, b: *T) -> bool;
}

/// Compares with the type's own order.
struct ByOrder![T: Ord] {
    @[inline]
    fun before(self: *Self, a: *T, b: *T) -> bool {
        return a.* < b.*;
    }
}

/// Compares with a function that returns an `Ordering`.
struct ByFunction![T] {
    cmp: fun(*T, *T) -> Ordering;

    @[inline]
    fun before(self: *Self, a: *T, b: *T) -> bool {
        return match (self.cmp)(a, b) {
            Ordering.Less => true,
            _ => false,
        };
    }
}

/// Compares the keys that a function gives.
struct ByKey![T, K: Ord] {
    key: fun(*T) -> K;

    @[inline]
    fun before(self: *Self, a: *T, b: *T) -> bool {
        return (self.key)(a) < (self.key)(b);
    }
}

// ---- What the sorts are called by ----

/// Sorts in ascending order, keeping equal elements in order.
@[unsafe]
pub fun sort![T: Ord](items: []mut T) {
    const how = ByOrder![T].{};
    stable![T, ByOrder![T]](slice_ptr(items) as RawPtr, items.len(), move how);
}

/// Sorts in the order of `cmp`, keeping elements it calls equal in order.
@[unsafe]
pub fun sort_by![T](items: []mut T, cmp: fun(*T, *T) -> Ordering) {
    const how = ByFunction![T].{ cmp: cmp };
    stable![T, ByFunction![T]](slice_ptr(items) as RawPtr, items.len(), move how);
}

/// Sorts in ascending order of the key that `key` gives for each element,
/// keeping elements with equal keys in order.
@[unsafe]
pub fun sort_by_key![T, K: Ord](items: []mut T, key: fun(*T) -> K) {
    const how = ByKey![T, K].{ key: key };
    stable![T, ByKey![T, K]](slice_ptr(items) as RawPtr, items.len(), move how);
}

/// Sorts in ascending order; equal elements may change places.
@[unsafe]
pub fun sort_unstable![T: Ord](items: []mut T) {
    const how = ByOrder![T].{};
    unstable![T, ByOrder![T]](slice_ptr(items) as RawPtr, items.len(), move how);
}

/// Sorts in the order of `cmp`; elements it calls equal may change places.
@[unsafe]
pub fun sort_unstable_by![T](items: []mut T, cmp: fun(*T, *T) -> Ordering) {
    const how = ByFunction![T].{ cmp: cmp };
    unstable![T, ByFunction![T]](slice_ptr(items) as RawPtr, items.len(), move how);
}

/// Sorts in ascending order of `key`; elements with equal keys may change places.
@[unsafe]
pub fun sort_unstable_by_key![T, K: Ord](items: []mut T, key: fun(*T) -> K) {
    const how = ByKey![T, K].{ key: key };
    unstable![T, ByKey![T, K]](slice_ptr(items) as RawPtr, items.len(), move how);
}

/// A new `Vec` holding copies of the elements of `items`: to sort a copy and
/// keep the original, `var c = copy_of(v[..]); sort(c[..]);`.
pub fun copy_of![T: core.Dup](items: []T) -> Vec![T] {
    var out = Vec![T](cap: items.len());
    for x <- items {
        out.push(x.dup());
    }
    return out;
}

// ---- Moving elements by address ----

/// The address of element `i`.
@[unsafe]
@[inline]
fun slot![T](start: RawPtr, i: usize) -> RawPtr {
    return ptr_offset(start, i * size_of![T]());
}

/// Whether element `a` comes before element `b`.
@[unsafe]
@[inline]
fun is_before![T, C: Before![T]](how: *C, start: RawPtr, a: usize, b: usize) -> bool {
    return how.before(slot![T](start, a) as *T, slot![T](start, b) as *T);
}

/// Copies `count` elements from `from` to `to`; they may overlap.
@[unsafe]
@[inline]
fun shift![T](to: RawPtr, from: RawPtr, count: usize) {
    slang_rt_mem_move(to, from, (count * size_of![T]()) as i64);
}

/// Swaps elements `a` and `b`.
@[unsafe]
@[inline]
fun swap![T](start: RawPtr, a: usize, b: usize) {
    const pa = slot![T](start, a);
    const pb = slot![T](start, b);
    const held = ptr_read![T](pa);
    slang_rt_mem_copy(pa, pb, size_of![T]() as i64);
    ptr_write![T](pb, move held);
}

/// Reverses elements `lo` up to `hi`.
@[unsafe]
fun reverse![T](start: RawPtr, lo: usize, hi: usize) {
    var a = lo;
    var b = hi;
    for a + 1 < b {
        b -= 1;
        swap![T](start, a, b);
        a += 1;
    }
}

/// Sorts elements `lo` up to `end`, of which `lo` up to `sorted` already are.
/// Stable: an element moves only past elements that come after it. Moves nothing while it compares,
/// so that a task cancelled in the comparison leaves every element in the slice, once.
@[unsafe]
fun insertion![T, C: Before![T]](how: *C, start: RawPtr, lo: usize, sorted: usize, end: usize) {
    for i <- sorted..end {
        if not is_before![T, C](how, start, i, i - 1) {
            continue;
        }
        var j = i - 1;
        for j > lo and is_before![T, C](how, start, i, j - 1) {
            j -= 1;
        }
        const key = ptr_read![T](slot![T](start, i));
        shift![T](slot![T](start, j + 1), slot![T](start, j), i - j);
        ptr_write![T](slot![T](start, j), move key);
    }
}

// ---- Stable: natural runs merged in powersort order ----
//
// A comparison may be a function of the user that waits or loops, and a task cancelled in it leaves
// the sort there. The two types below put back in their destructors what the sort owes by then.

/// Memory for the elements that a merge sets aside. Freed on every way out of the sort.
struct Buffer {
    at: RawPtr;

    @[unsafe]
    fun drop(self: *mut Self) {
        slang_rt_mem_free(self.at);
    }
}

/// The elements of a merge that are still in the buffer, and the gap in the slice that is just as
/// large. Its destructor moves them there, so every element is in the slice again: in order after a
/// merge that ended, in some order after one that was cut short.
struct SetAside![T] {
    from: RawPtr;
    to: RawPtr;
    count: usize;

    @[unsafe]
    fun drop(self: *mut Self) {
        shift![T](self.to, self.from, self.count);
    }
}

/// Sorts stably with at most n/2 elements of extra memory.
@[unsafe]
fun stable![T, C: Before![T]](start: RawPtr, n: usize, by: C) {
    const how = by.&;
    if n < 2 {
        return;
    }
    if n <= SMALL {
        insertion![T, C](how, start, 0, 1, n);
        return;
    }
    const memory = Buffer.{
        at: slang_rt_mem_alloc(((n / 2 + 1) * size_of![T]()) as i64, align_of![T]() as u64),
    };
    const buffer = memory.at;
    // Runs not merged yet: where each starts and, for all but the first, the
    // power of the boundary before it.
    var starts: [MAX_PENDING]usize;
    var powers: [MAX_PENDING]usize;
    var pending: usize = 0;
    var lo: usize = 0;
    for lo < n {
        const hi = next_run![T, C](how, start, lo, n);
        if pending > 0 {
            const prev = starts[pending - 1];
            const power = node_power(n, prev, lo - prev, hi - lo);
            // Merge what lies deeper in the tree than the new boundary.
            for pending > 1 and powers[pending - 1] > power {
                merge![T, C](how, start, buffer, starts[pending - 2], starts[pending - 1], lo);
                pending -= 1;
            }
            powers[pending] = power;
        }
        starts[pending] = lo;
        pending += 1;
        lo = hi;
    }
    for pending > 1 {
        merge![T, C](how, start, buffer, starts[pending - 2], starts[pending - 1], n);
        pending -= 1;
    }
}

/// Finds the run that starts at `lo`, makes it ascending and at least MIN_RUN
/// long (or up to `n`), and returns where it ends.
@[unsafe]
fun next_run![T, C: Before![T]](how: *C, start: RawPtr, lo: usize, n: usize) -> usize {
    var hi = lo + 1;
    if hi < n {
        if is_before![T, C](how, start, hi, hi - 1) {
            // Strictly descending, so reversing it keeps equal elements in order.
            for hi + 1 < n and is_before![T, C](how, start, hi + 1, hi) {
                hi += 1;
            }
            hi += 1;
            reverse![T](start, lo, hi);
        } else {
            for hi + 1 < n and not is_before![T, C](how, start, hi + 1, hi) {
                hi += 1;
            }
            hi += 1;
        }
    }
    if hi - lo < MIN_RUN and hi < n {
        const longer = if lo + MIN_RUN < n { yield lo + MIN_RUN; } else { yield n; };
        insertion![T, C](how, start, lo, hi, longer);
        hi = longer;
    }
    return hi;
}

/// The depth in a balanced merge tree of the boundary between the run of `n1`
/// elements at `s1` and the next one of `n2`, in a slice of `n` (powersort).
fun node_power(n: usize, s1: usize, n1: usize, n2: usize) -> usize {
    var a = 2 * s1 + n1;
    var b = a + n1 + n2;
    var power: usize = 0;
    for {
        power += 1;
        if a >= n {
            a -= n;
            b -= n;
        } else if b >= n {
            break;
        }
        a *= 2;
        b *= 2;
    }
    return power;
}

/// Merges the ascending elements `lo` up to `mid` with `mid` up to `hi`. Of
/// equal elements, those from the left come first.
@[unsafe]
fun merge![T, C: Before![T]](how: *C, start: RawPtr, buffer: RawPtr, lo: usize, mid: usize,
                             hi: usize) {
    if not is_before![T, C](how, start, mid, mid - 1) {
        return;
    }
    // Elements already in their place at either end take no part.
    const first = upper_bound![T, C](how, start, lo, mid, slot![T](start, mid) as *T);
    const last = lower_bound![T, C](how, start, mid, hi, slot![T](start, mid - 1) as *T);
    const left = mid - first;
    const right = last - mid;
    if left <= right {
        // The left part to the buffer, then forwards.
        shift![T](buffer, slot![T](start, first), left);
        var rest = SetAside![T].{ from: buffer, to: slot![T](start, first), count: left };
        var j = mid;
        for rest.count > 0 and j < last {
            if how.before(slot![T](start, j) as *T, rest.from as *T) {
                shift![T](rest.to, slot![T](start, j), 1);
                j += 1;
            } else {
                shift![T](rest.to, rest.from, 1);
                rest.from = slot![T](rest.from, 1);
                rest.count -= 1;
            }
            rest.to = slot![T](rest.to, 1);
        }
    } else {
        // The right part to the buffer, then backwards.
        shift![T](buffer, slot![T](start, mid), right);
        // The gap ends before what is merged and starts after the left elements still to come.
        var rest = SetAside![T].{ from: buffer, to: slot![T](start, mid), count: right };
        var j = mid;
        for rest.count > 0 and j > first {
            const out = slot![T](start, j + rest.count - 1);
            if how.before(slot![T](buffer, rest.count - 1) as *T, slot![T](start, j - 1) as *T) {
                shift![T](out, slot![T](start, j - 1), 1);
                j -= 1;
                rest.to = slot![T](start, j);
            } else {
                shift![T](out, slot![T](buffer, rest.count - 1), 1);
                rest.count -= 1;
            }
        }
    }
}

/// The first of elements `lo` up to `hi`, which are ascending, that `x` comes before.
@[unsafe]
fun upper_bound![T, C: Before![T]](how: *C, start: RawPtr, lo: usize, hi: usize, x: *T) -> usize {
    var a = lo;
    var b = hi;
    for a < b {
        const m = a + (b - a) / 2;
        if how.before(x, slot![T](start, m) as *T) {
            b = m;
        } else {
            a = m + 1;
        }
    }
    return a;
}

/// The first of elements `lo` up to `hi`, which are ascending, that does not come before `x`.
@[unsafe]
fun lower_bound![T, C: Before![T]](how: *C, start: RawPtr, lo: usize, hi: usize, x: *T) -> usize {
    var a = lo;
    var b = hi;
    for a < b {
        const m = a + (b - a) / 2;
        if how.before(slot![T](start, m) as *T, x) {
            a = m + 1;
        } else {
            b = m;
        }
    }
    return a;
}

// ---- Unstable: pattern-defeating quicksort ----

/// Sorts without extra memory beyond O(log n) of stack.
@[unsafe]
fun unstable![T, C: Before![T]](start: RawPtr, n: usize, by: C) {
    const how = by.&;
    if n < 2 {
        return;
    }
    // Sorted or reversed input takes one pass.
    var run: usize = 1;
    const falling = is_before![T, C](how, start, 1, 0);
    if falling {
        for run < n and is_before![T, C](how, start, run, run - 1) {
            run += 1;
        }
    } else {
        for run < n and not is_before![T, C](how, start, run, run - 1) {
            run += 1;
        }
    }
    if run == n {
        if falling {
            reverse![T](start, 0, n);
        }
        return;
    }
    var limit: usize = 0;
    var m = n;
    for m > 1 {
        limit += 2;
        m /= 2;
    }
    quick![T, C](how, start, 0, n, limit, false, 0);
}

/// Sorts elements `lo` up to `hi`. With `has_floor`, element `floor` (just
/// before `lo`) is the pivot of an earlier partition and no element comes before it.
@[unsafe]
fun quick![T, C: Before![T]](how: *C, start: RawPtr, lo_in: usize, hi_in: usize, limit_in: usize,
                             has_floor_in: bool, floor_in: usize) {
    var lo = lo_in;
    var hi = hi_in;
    var limit = limit_in;
    var has_floor = has_floor_in;
    var floor = floor_in;
    for {
        const len = hi - lo;
        if len <= SMALL {
            if len > 1 {
                insertion![T, C](how, start, lo, lo + 1, hi);
            }
            return;
        }
        if limit == 0 {
            heapsort![T, C](how, start, lo, hi);
            return;
        }
        choose_pivot![T, C](how, start, lo, hi);
        // Many elements equal to an earlier pivot: put them first and skip them.
        if has_floor and not is_before![T, C](how, start, floor, lo) {
            lo = partition_equal![T, C](how, start, lo, hi) + 1;
            continue;
        }
        const p = partition![T, C](how, start, lo, hi);
        const left = p - lo;
        const right = hi - p - 1;
        if left < len / 8 or right < len / 8 {
            limit -= 1;
            break_patterns![T](start, lo, p);
            break_patterns![T](start, p + 1, hi);
        }
        // The smaller side by recursion keeps the stack O(log n).
        if left < right {
            quick![T, C](how, start, lo, p, limit, has_floor, floor);
            lo = p + 1;
            has_floor = true;
            floor = p;
        } else {
            quick![T, C](how, start, p + 1, hi, limit, true, p);
            hi = p;
        }
    }
}

/// Puts a median of three, or of three medians for long ranges, at `lo`.
@[unsafe]
fun choose_pivot![T, C: Before![T]](how: *C, start: RawPtr, lo: usize, hi: usize) {
    const len = hi - lo;
    const mid = lo + len / 2;
    var m = mid;
    if len >= 128 {
        const step = len / 8;
        const a = median3![T, C](how, start, lo, lo + step, lo + 2 * step);
        const b = median3![T, C](how, start, mid - step, mid, mid + step);
        const c = median3![T, C](how, start, hi - 1 - 2 * step, hi - 1 - step, hi - 1);
        m = median3![T, C](how, start, a, b, c);
    } else {
        m = median3![T, C](how, start, lo, mid, hi - 1);
    }
    swap![T](start, lo, m);
}

/// The index of the median of elements `a`, `b` and `c`.
@[unsafe]
fun median3![T, C: Before![T]](how: *C, start: RawPtr, a: usize, b: usize, c: usize) -> usize {
    const ab = is_before![T, C](how, start, a, b);
    const bc = is_before![T, C](how, start, b, c);
    if ab == bc {
        return b;
    }
    const ac = is_before![T, C](how, start, a, c);
    return if ab == ac { yield c; } else { yield a; };
}

/// Partitions elements `lo + 1` up to `hi` around the pivot at `lo`: those
/// before it first. Puts the pivot between and returns where.
@[unsafe]
fun partition![T, C: Before![T]](how: *C, start: RawPtr, lo: usize, hi: usize) -> usize {
    // Branchless Lomuto: each element is swapped to the boundary, which moves on
    // only when the element comes before the pivot.
    var store = lo + 1;
    for j <- (lo + 1)..hi {
        const goes_left = is_before![T, C](how, start, j, lo);
        swap![T](start, store, j);
        store += goes_left as usize;
    }
    const p = store - 1;
    swap![T](start, lo, p);
    return p;
}

/// Puts the elements of `lo + 1` up to `hi` that the pivot at `lo` does not
/// come before (equal to it) first; returns the last of them.
@[unsafe]
fun partition_equal![T, C: Before![T]](how: *C, start: RawPtr, lo: usize, hi: usize) -> usize {
    var store = lo;
    for j <- (lo + 1)..hi {
        const equal = not is_before![T, C](how, start, lo, j);
        if equal {
            store += 1;
            swap![T](start, store, j);
        }
    }
    return store;
}

/// Swaps a few elements to break patterns that made partitions uneven.
@[unsafe]
fun break_patterns![T](start: RawPtr, lo: usize, hi: usize) {
    const len = hi - lo;
    if len < 8 {
        return;
    }
    var seed = len as u64;
    const mid = lo + len / 2 - 1;
    for k <- 0..3 as usize {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        const other = lo + (seed % (len as u64)) as usize;
        swap![T](start, mid + k, other);
    }
}

/// Heapsort of elements `lo` up to `hi`, when partitions keep being uneven.
@[unsafe]
fun heapsort![T, C: Before![T]](how: *C, start: RawPtr, lo: usize, hi: usize) {
    const len = hi - lo;
    var i = len / 2;
    for i > 0 {
        i -= 1;
        sift_down![T, C](how, start, lo, i, len);
    }
    var end = len;
    for end > 1 {
        end -= 1;
        swap![T](start, lo, lo + end);
        sift_down![T, C](how, start, lo, 0, end);
    }
}

/// Moves element `root` of the heap of `len` elements at `lo` down to its place.
@[unsafe]
fun sift_down![T, C: Before![T]](how: *C, start: RawPtr, lo: usize, root_in: usize, len: usize) {
    var root = root_in;
    for {
        var child = 2 * root + 1;
        if child >= len {
            return;
        }
        if child + 1 < len and is_before![T, C](how, start, lo + child, lo + child + 1) {
            child += 1;
        }
        if not is_before![T, C](how, start, lo + root, lo + child) {
            return;
        }
        swap![T](start, lo + root, lo + child);
        root = child;
    }
}
