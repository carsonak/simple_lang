struct Entry![K, V] { key: K; value: V; }

/// The kept value for `key`, or else the one that `make` gives.
pub fun Cache![K: Eq + Copy, V: Copy].get_or(self: *mut Self, key: K, make: fun(K) -> V) -> V {
    for entry <- self.entries.as_slice() {
        if entry.key == key { return entry.value; }
    }
    self.misses += 1;
    const value = make(key);
    if self.entries.len() == self.limit { _ = self.entries.pop(); }
    self.entries.push(Entry![K, V].{ key: key, value: value });
    return value;
}
