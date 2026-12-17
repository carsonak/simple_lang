/// Loops over collections. `for x <- v` lends the elements: `Vec` and `List` have
/// `op [..]`, so it goes through their slice, and the others have `op iter`.
/// `for x <- move v` hands them out with `op iter_move`.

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
        for self.slot < self.map.slots {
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

/// The elements of a `Vec` that a loop was given. Those that it leaves are destroyed
/// with it.
pub struct MovedVec![T] {
    items: Vec![T];
    at: usize;

    @[unsafe]
    @[inline]
    pub fun next(self: *mut Self) -> Option![T] {
        if self.at >= self.items.length {
            return Option![T].None;
        }
        const at = self.at;
        self.at += 1;
        return Option![T].Some(ptr_read![T](self.items.slot(at)));
    }

    @[unsafe]
    pub fun drop(self: *mut Self) {
        for self.at < self.items.length {
            self.at += 1;
            drop_in_place![T](self.items.slot(self.at - 1));
        }
        self.items.length = 0;
    }
}

op Vec![T].iter_move(self: Self) -> MovedVec![T] {
    self.arena.check();
    return MovedVec![T].{ items: move self, at: 0 };
}

/// The elements of a `Deque` that a loop was given, from the front to the back.
pub struct MovedDeque![T] {
    items: Deque![T];

    pub fun next(self: *mut Self) -> Option![T] {
        return self.items.pop_front();
    }
}

op Deque![T].iter_move(self: Self) -> MovedDeque![T] {
    return MovedDeque![T].{ items: move self };
}

/// The entries of a `HashMap` that a loop was given, in any order.
pub struct MovedMap![K: Eq + Hash, V] {
    map: HashMap![K, V];
    slot: usize;

    @[unsafe]
    pub fun next(self: *mut Self) -> Option![(K, V)] {
        for self.slot < self.map.slots {
            const at = self.slot;
            self.slot += 1;
            if self.map.state(at) == 1 {
                ptr_write![u8](ptr_offset(self.map.states, at), 2);
                return Option![(K, V)].Some((ptr_read![K](self.map.key_slot(at)), ptr_read![V](self.map.val_slot(at))));
            }
        }
        return Option![(K, V)].None;
    }
}

op HashMap![K: Eq + Hash, V].iter_move(self: Self) -> MovedMap![K, V] {
    self.arena.check();
    return MovedMap![K, V].{ map: move self, slot: 0 };
}

/// The elements of a `HashSet` that a loop was given, in any order.
pub struct MovedSet![T: Eq + Hash] {
    inner: MovedMap![T, u8];

    pub fun next(self: *mut Self) -> Option![T] {
        for item, _ <- self.inner {
            return Option![T].Some(move item);
        }
        return Option![T].None;
    }
}

@[unsafe]
op HashSet![T: Eq + Hash].iter_move(self: Self) -> MovedSet![T] {
    const map = ptr_read![HashMap![T, u8]](self.inner.& as RawPtr);
    forget(move self);
    return MovedSet![T].{ inner: MovedMap![T, u8].{ map: map, slot: 0 } };
}
