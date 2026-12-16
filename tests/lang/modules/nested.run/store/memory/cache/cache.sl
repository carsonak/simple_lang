import std.collections;

/// Keeps the last values that a function gave.
pub struct Cache![K: Eq + Copy, V: Copy] {
    entries: collections.Vec![Entry![K, V]];
    limit: usize;
    pub misses: i64;

    pub fun new(limit: usize) -> Self {
        return Cache![K, V].{ entries: collections.Vec![Entry![K, V]](), limit: limit, misses: 0 };
    }
    pub fun len(self: *Self) -> usize { return self.entries.len(); }
}
