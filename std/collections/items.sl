/// Going through the collections that do not keep their elements side by side.
/// `Vec` and `List` have `op [..]`, so a loop goes through their slice.

import std.core;

/// The elements of a `Deque`, from the front to the back. Made by `for x <- deque`.
pub struct DequeItems![T] {
    deque: *Deque![T];
    at: usize;

    @[unsafe]
    @[inline]
    pub fun next(self: *mut Self) -> Option![*T] {
        if self.at >= self.deque.length {
            return Option![*T].None;
        }
        const found = self.deque.slot(self.at) as *T;
        self.at += 1;
        return Option![*T].Some(found);
    }
}

op Deque![T].iter(self: *Self) -> DequeItems![T] {
    self.arena.check();
    return DequeItems![T].{ deque: self, at: 0 };
}

/// The keys and values of a `HashMap`, in an order that differs from run to run.
/// Made by `for key, value <- map`.
pub struct MapItems![K: Eq + Hash, V] {
    map: *HashMap![K, V];
    slot: usize;

    @[unsafe]
    pub fun next(self: *mut Self) -> Option![(*K, *V)] {
        for self.slot < self.map.cap {
            const at = self.slot;
            self.slot += 1;
            if self.map.state(at) == 1 {
                return Option![(*K, *V)].Some((self.map.key_slot(at) as *K, self.map.val_slot(at) as *V));
            }
        }
        return Option![(*K, *V)].None;
    }
}

op HashMap![K: Eq + Hash, V].iter(self: *Self) -> MapItems![K, V] {
    self.arena.check();
    return MapItems![K, V].{ map: self, slot: 0 };
}

/// The elements of a `HashSet`, in an order that differs from run to run. Made by
/// `for x <- set`.
pub struct SetItems![T: Eq + Hash] {
    inner: MapItems![T, u8];

    pub fun next(self: *mut Self) -> Option![*T] {
        return match self.inner.next() {
            Some(entry) => Option![*T].Some(entry.0),
            None => Option![*T].None,
        };
    }
}

op HashSet![T: Eq + Hash].iter(self: *Self) -> SetItems![T] {
    return SetItems![T].{ inner: MapItems![T, u8].{ map: self.inner.&, slot: 0 } };
}
