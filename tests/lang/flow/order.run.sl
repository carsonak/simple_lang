//@ rule: expr.order
import std.io;

packed struct Bits { low: u3; high: u5; }

fun say![T](what: str, value: T) -> T {
    println(what);
    return move value;
}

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
}
