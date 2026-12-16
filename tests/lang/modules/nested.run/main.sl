//@ rule: module.order
//@ rule: module.own
//@ rule: generic.interface
// A program over nested directories. Types, interfaces, generic code, closures and
// constants of one module are used from others, whose names may be the same.
import shapes;
import shapes.flat;
import shapes.solid as body;
import store.memory.cache;

/// Has the name of a type in `shapes.flat`, which must not mix them up.
struct Square { label: str; }

/// Fits `shapes.Shape` without naming it.
struct Line { length: i64; fun area(self: *Self) -> i64 { return 0; } fun name(self: *Self) -> str { return "line"; } }

fun main() {
    const mine = Square.{ label: "mine" };
    const square = flat.Square.{ side: 3 };
    println(f"{mine.label} {shapes.describe(square.&)} {shapes.describe(Line.{ length: 2 }.&)}");
    println(f"{body.volume(square.&, flat.UNIT * 4)} {body.SIDES} {flat.SIDES}");

    var numbers = cache.Cache![i64, i64](2);
    const by = 10;
    const times = fun[by](n: i64) -> i64 { return n * by; };
    println(f"{numbers.get_or(1, times)} {numbers.get_or(1, fun(n: i64) -> i64 { return 0; })}");
    _ = numbers.get_or(2, times);
    _ = numbers.get_or(3, times);
    println(f"{numbers.len()} {numbers.misses}");

    var names = cache.Cache![str, flat.Square](1);
    println(f"{names.get_or("four", fun(key: str) -> flat.Square { return flat.Square.{ side: key.len() as i64 }; }).area()}");
}
