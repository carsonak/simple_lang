//@ rule: expr.order
import std.io;

packed struct Bits { low: u3; high: u5; }

fun say![T](what: str, value: T) -> T {
    println(what);
    return move value;
}

struct Pair { left: String; right: String; }
fun join(left: String, right: String = String("default"), end: str = "") -> i64 {
    println(f"{left}+{right}{end}");
    return 0;
}
fun sum(first: i64, ...rest: []i64) -> i64 { return first + rest[0] * 10 + rest[1] * 100; }

fun main() {
    var a = [1, 2, 3];
    _ = say("left", 1) + say("right", 2);
    _ = (say("first", 1), say("second", 2));
    _ = a[0..3][say("index", 1)];
    _ = say("slice", a[0..3])[say("then index", 1)];
    _ = say("sliced", a[0..3])[say("start", 0)..say("end", 2)];
    a[say("place", 1 as usize)] = say("value before", 7);
    a[say("place", 1 as usize)] += say("value before", 1);
    var b = Bits.{ low: 1, high: 2 };
    b.&mut.low = { b.high = 9; yield 3; };
    println(f"{a[1]} {b.low} {b.high}");
    // As written, not as declared.
    const p = Pair.{ right: say("right", String("r")), left: say("left", String("l")) };
    println(f"{p.left}{p.right}");
    _ = join(right: say("right", String("r")), left: say("left", String("l")));
    _ = join(end: say("end", "."), left: say("left", String("l")));
    println(f"{sum(say("1", 1), say("2", 2), say("3", 3))}");
}
