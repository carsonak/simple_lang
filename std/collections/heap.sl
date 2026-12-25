/// BinaryHeap: gives back its elements in order.

import std.core;

pub struct BinaryHeap![T: Ord] {
    data: Vec![T];

    pub fun new(cap: usize = 0) -> Self {
        return BinaryHeap![T].{ data: Vec![T](cap: cap) };
    }

    /// Takes over the elements of an array.
    @[unsafe]
    pub fun from![N: usize](items: [N]T) -> Self {
        const all = core.Items![T].over(items.& as RawPtr, N);
        forget(move items);
        return BinaryHeap![T].from_items(move all);
    }

    fun from_items(items: core.Items![T]) -> Self {
        var out = BinaryHeap![T](cap: items.left);
        for item <- move items {
            out.push(move item);
        }
        return out;
    }

    pub fun len(self: *Self) -> usize {
        return self.data.len();
    }

    pub fun is_empty(self: *Self) -> bool {
        return self.len() == 0;
    }

    pub fun push(self: *mut Self, val: T) {
        self.data.push(move val);
        var idx = self.data.len() - 1;
        for idx > 0 {
            const parent = (idx - 1) / 2;
            if self.data.get_unchecked(idx).* <= self.data.get_unchecked(parent).* {
                break;
            }
            self.data.swap(idx, parent);
            idx = parent;
        }
    }

    pub fun peek(self: *Self) -> Option![*T] {
        return self.data.get(0);
    }

    pub fun pop(self: *mut Self) -> Option![T] {
        const n = self.data.len();
        if n == 0 {
            return Option![T].None;
        }
        self.data.swap(0, n - 1);
        const top = self.data.pop();
        const m = n - 1;
        var idx: usize = 0;
        for {
            var best = idx * 2 + 1;
            if best >= m {
                break;
            }
            const right = best + 1;
            if right < m and self.data.get_unchecked(right).* > self.data.get_unchecked(best).* {
                best = right;
            }
            if self.data.get_unchecked(idx).* >= self.data.get_unchecked(best).* {
                break;
            }
            self.data.swap(idx, best);
            idx = best;
        }
        return top;
    }

    /// Writes the elements, the largest first and the others in no certain order: `[3, 1, 2]`.
    pub fun fmt(self: *Self, buf: *mut FmtBuf) {
        self.data.fmt(buf);
    }

    /// Writes the call that makes an equal one: `collections.BinaryHeap![i64].from([3, 1, 2])`.
    pub fun repr(self: *Self, buf: *mut FmtBuf) {
        buf.write_str(f"{type_name![BinaryHeap![T]]()}.from({self.data[..]:r})" as str);
    }
}
