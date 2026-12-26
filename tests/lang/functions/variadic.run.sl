//@ rule: fun.list
import std.collections;

fun sum(...numbers: i64) -> i64 {
    var total = 0;
    for n <- numbers { total += n; }
    return total;
}

fun sum_lens(...parts: String) -> usize {
    var total: usize = 0;
    for p <- parts { total += p.len(); }
    return total;
}

fun count_any(...items: Any) -> usize {
    return items.len();
}

interface Shape {
    fun area(self: *Self) -> i64;
}

struct Square {
    side: i64;
    fun area(self: *Self) -> i64 { return self.side * self.side; }
}

fun total_area(...shapes: *Shape) -> i64 {
    var total = 0;
    for s <- shapes { total += s.area(); }
    return total;
}

fun tag(prefix: str, sep: str = ",", ...items: str) -> String {
    var out = String(prefix);
    out.push_str(":");
    for i, item <- items {
        if i > 0 { out.push_str(sep); }
        out.push_str(item);
    }
    return out;
}

fun record(log: *mut collections.Vec![i64], id: i64) -> i64 {
    log.push(id);
    return id;
}

fun ordered(a: i64, sep: i64 = 0, ...xs: i64) -> i64 {
    return a + sep + sum(...xs);
}

fun first![T: Copy](...xs: T) -> T {
    return xs[0];
}

fun count_with_first![T: Copy](head: T, ...rest: T) -> usize {
    return 1 + rest.len();
}

struct Holder![T: Copy] {
    total: usize;
    fun from_all(...xs: T) -> Self {
        return Holder![T].{ total: xs.len() };
    }
}

struct Bag {
    total: i64;
    fun new(...xs: i64) -> Self {
        return Bag.{ total: sum(...xs) };
    }
    fun add_all(self: *mut Self, ...xs: i64) {
        self.total += sum(...xs);
    }
}

interface Collector {
    fun add(self: *mut Self, ...xs: i64);
    fun value(self: *Self) -> i64;
}

struct Accum {
    total: i64;
    fun add(self: *mut Self, ...xs: i64) {
        self.total += sum(...xs);
    }
    fun value(self: *Self) -> i64 {
        return self.total;
    }
}

fun feed_generic![C: Collector](c: *mut C) {
    c.add();
    c.add(1, 2);
    const more = [3, 4];
    c.add(...more);
}

interface Maker {
    fun make(...xs: i64) -> Self;
}

struct Made {
    n: i64;
    fun make(...xs: i64) -> Self { return Made.{ n: sum(...xs) }; }
}

fun build_static![M: Maker]() -> M {
    return M.make(10, 20, 30);
}

fun sum_str_lens(...xs: str) -> usize {
    var n: usize = 0;
    for x <- xs { n += x.len(); }
    return n;
}

fun main() {
    // 0, 1, many positional arguments
    println(f"{sum()} {sum(5)} {sum(1, 2, 3)}");

    // Spread alone: fixed array, immutable slice, mutable slice, Vec[..]
    const fixed = [4, 5, 6];
    var mut_arr = [7, 8];
    const sl: []i64 = fixed[1..];
    const msl: []mut i64 = mut_arr[..];
    var vec = collections.Vec![i64]();
    vec.push(10);
    vec.push(20);
    println(f"{sum(...fixed)} {sum(...sl)} {sum(...msl)} {sum(...vec[..])}");

    // Non-Copy spread borrows without moving
    const words = [String("hi"), String("there")];
    println(f"{sum_lens(...words)} {words[0]} {words[1]}");
    const owned = String("ab");
    println(f"{sum_lens(move owned, String("cde"))}");

    // Heterogeneous via Any and *Shape
    const sq1 = Square.{ side: 2 };
    const sq2 = Square.{ side: 3 };
    println(f"{count_any(1, "x", true)} {total_area(sq1.& as *Shape, sq2.& as *Shape)}");

    // Defaults before `...` and evaluation order
    const items = ["x", "y"];
    println(f"{tag("a")}|{tag("a", "b", "c")}|{tag("a", "b", "c", sep: ";")}|{tag("a", sep: ";")}|{tag("a", ...items, sep: "-")}");
    var log = collections.Vec![i64]();
    const res = ordered(record(log.&mut, 1), record(log.&mut, 2), record(log.&mut, 3), sep: record(log.&mut, 4));
    println(f"{res} {log}");

    // Generic inference (positional, spread, literals, static owner inference)
    println(f"{first(7, 8)} {first("ok")} {first(...fixed)} {first(...sl)}");
    println(f"{count_with_first(1 as i32, 2, 3)} {Holder.from_all(10, 20, 30).total}");

    // Function value signature takes []T
    const f: fun([]i64) -> i64 = sum;
    println(f"{f(fixed[..])}");

    // Constructors and methods
    var bag = Bag();
    bag.add_all(1, 2);
    bag.add_all(...fixed);
    println(f"{bag.total} {Bag(10, 20).total}");

    // Interface generic bound, dynamic interface value, and static bound
    var acc = Accum.{ total: 0 };
    feed_generic(acc.&mut);
    const dyn_acc: *mut Collector = acc.&mut as *mut Collector;
    dyn_acc.add();
    dyn_acc.add(5);
    dyn_acc.add(...fixed);
    const made = build_static![Made]();
    println(f"{acc.value()} {made.n}");

    // Coroutine call with variadic args
    const t = cor sum_str_lens("ab", "cde");
    println(f"{wait t}");
}
