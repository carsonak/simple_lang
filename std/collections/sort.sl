/// Sorting of slices, and with them of arrays and `Vec`: `sort(v[..])`.

import std.core;

/// Sorts in ascending order, keeping equal elements in place.
pub fun sort![T: Ord](items: []mut T) {
    sort_by(items, core.compare![T]);
}

/// Sorts in ascending order of `cmp`, keeping equal elements in place.
@[unsafe]
pub fun sort_by![T](items: []mut T, cmp: fun(*T, *T) -> Ordering) {
    if items.len() < 2 {
        return;
    }
    const start = items[0].&mut as RawPtr;
    const size = size_of![T]();
    for i <- 1..items.len() {
        const key = ptr_read![T](ptr_offset(start, i * size));
        var j = i;
        for j > 0 {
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
