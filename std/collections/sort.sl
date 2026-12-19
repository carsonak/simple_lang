/// Sorting of slices, and with them of arrays and `Vec`: `sort(v[..])`.

import std.core;

/// Runs shorter than this are made longer with insertion sort before they
/// are merged; below it, insertion sort is faster than merging.
const SHORT_RUN: usize = 24;

/// Sorts in ascending order, keeping equal elements in place.
pub fun sort![T: Ord](items: []mut T) {
    sort_by(items, core.compare![T]);
}

/// Sorts in ascending order of `cmp`, keeping equal elements in place.
///
/// A merge sort that takes the runs already in order as they are, so sorted
/// and reversed input take one pass: O(n log n) comparisons at most, and n
/// elements of extra memory.
@[unsafe]
pub fun sort_by![T](items: []mut T, cmp: fun(*T, *T) -> Ordering) {
    const n = items.len();
    if n < 2 {
        return;
    }
    const start = items[0].&mut as RawPtr;
    const size = size_of![T]();
    if n <= SHORT_RUN {
        insertion_sort![T](start, size, 0, 1, n, cmp);
        return;
    }
    // Split into runs, each in ascending order and at least SHORT_RUN long
    // (but for the last), and note where each ends.
    var ends = Vec![usize]();
    var lo: usize = 0;
    for lo < n {
        var hi = lo + 1;
        if hi < n {
            if is_less![T](start, size, hi, hi - 1, cmp) {
                // Strictly descending: reversing it keeps equal elements in
                // order, as there are none.
                for hi + 1 < n and is_less![T](start, size, hi + 1, hi, cmp) {
                    hi += 1;
                }
                hi += 1;
                reverse(start, size, lo, hi);
            } else {
                for hi + 1 < n and not is_less![T](start, size, hi + 1, hi, cmp) {
                    hi += 1;
                }
                hi += 1;
            }
        }
        if hi - lo < SHORT_RUN {
            var longer = lo + SHORT_RUN;
            if longer > n {
                longer = n;
            }
            insertion_sort![T](start, size, lo, hi, longer, cmp);
            hi = longer;
        }
        ends.push(hi);
        lo = hi;
    }
    // Merge neighbouring runs until one is left.
    const buffer = slang_rt_mem_alloc((n * size) as i64);
    for ends.len() > 1 {
        var merged = Vec![usize]();
        var from: usize = 0;
        var i: usize = 0;
        for i < ends.len() {
            if i + 1 < ends.len() {
                merge![T](start, buffer, size, from, ends[i], ends[i + 1], cmp);
                from = ends[i + 1];
                merged.push(from);
                i += 2;
            } else {
                from = ends[i];
                merged.push(from);
                i += 1;
            }
        }
        ends = move merged;
    }
    slang_rt_mem_free(buffer);
}

/// Whether element `a` comes before element `b`.
@[unsafe]
@[inline]
fun is_less![T](start: RawPtr, size: usize, a: usize, b: usize, cmp: fun(*T, *T) -> Ordering)
    -> bool {
    return match cmp(ptr_offset(start, a * size) as *T, ptr_offset(start, b * size) as *T) {
        Ordering.Less => true,
        _ => false,
    };
}

/// Sorts elements `lo` up to `end`, of which `lo` up to `sorted` already are.
@[unsafe]
fun insertion_sort![T](start: RawPtr, size: usize, lo: usize, sorted: usize, end: usize,
                       cmp: fun(*T, *T) -> Ordering) {
    for i <- sorted..end {
        const key = ptr_read![T](ptr_offset(start, i * size));
        var j = i;
        for j > lo {
            const before = ptr_offset(start, (j - 1) * size);
            match cmp(before as *T, key.&) {
                Ordering.Greater => {}
                _ => { break; }
            }
            slang_rt_mem_copy(ptr_offset(start, j * size), before, size as i64);
            j -= 1;
        }
        ptr_write![T](ptr_offset(start, j * size), move key);
    }
}

/// Reverses elements `lo` up to `hi`.
@[unsafe]
fun reverse(start: RawPtr, size: usize, lo: usize, hi: usize) {
    const held = slang_rt_mem_alloc(size as i64);
    var a = lo;
    var b = hi - 1;
    for a < b {
        const pa = ptr_offset(start, a * size);
        const pb = ptr_offset(start, b * size);
        slang_rt_mem_copy(held, pa, size as i64);
        slang_rt_mem_copy(pa, pb, size as i64);
        slang_rt_mem_copy(pb, held, size as i64);
        a += 1;
        b -= 1;
    }
    slang_rt_mem_free(held);
}

/// Merges the sorted elements `lo` up to `mid` with `mid` up to `hi`. The
/// left run goes to `buffer` first; on a tie it wins, so equal elements keep
/// their order.
@[unsafe]
fun merge![T](start: RawPtr, buffer: RawPtr, size: usize, lo: usize, mid: usize, hi: usize,
              cmp: fun(*T, *T) -> Ordering) {
    // Already in order: nothing to do.
    if not is_less![T](start, size, mid, mid - 1, cmp) {
        return;
    }
    const left = mid - lo;
    slang_rt_mem_copy(buffer, ptr_offset(start, lo * size), (left * size) as i64);
    var i: usize = 0;
    var j = mid;
    var out = lo;
    for i < left and j < hi {
        const right_first = match cmp(ptr_offset(start, j * size) as *T,
                                      ptr_offset(buffer, i * size) as *T) {
            Ordering.Less => true,
            _ => false,
        };
        if right_first {
            slang_rt_mem_copy(ptr_offset(start, out * size), ptr_offset(start, j * size),
                              size as i64);
            j += 1;
        } else {
            slang_rt_mem_copy(ptr_offset(start, out * size), ptr_offset(buffer, i * size),
                              size as i64);
            i += 1;
        }
        out += 1;
    }
    // What is left of the right run is in place already.
    if i < left {
        slang_rt_mem_copy(ptr_offset(start, out * size), ptr_offset(buffer, i * size),
                          ((left - i) * size) as i64);
    }
}
