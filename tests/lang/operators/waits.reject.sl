//@ rule: op.waits
import std.collections;
import std.core;
import std.sync;

struct Locked {
    value: sync.Mutex![i64];
    op ==(self: *Self, other: *Self) -> bool { //~ S0068
        return self.value.lock().* == other.value.lock().*;
    }
    op hash(self: *Self, h: *mut core.Hasher) { //~ S0068
        h.add(self.read().&);
    }
    fun read(self: *Self) -> i64 { return self.value.lock().*; }
}

struct Received {
    from: Chan![i64];
    op <=>(self: *Self, other: *Self) -> Ordering { //~ S0068
        return <-self.from <=> <-other.from;
    }
}

struct Named {
    name: String;
    ready: sync.WaitGroup;
    op borrow(self: *Self) -> str { //~ S0068
        self.ready.wait();
        return self.name as str;
    }
}

fun work() -> i64 { return 1; }

struct Started {
    n: i64;
    op ==(self: *Self, other: *Self) -> bool { //~ S0068
        const other_work = cor work();
        return self.n == other.n;
    }
}

fun main() {
    // Only the type is to blame, not the list that compares it.
    const a = collections.Vec![Locked]();
    const b = collections.Vec![Locked]();
    println(a == b);
}
