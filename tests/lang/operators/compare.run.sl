//@ rule: op.compare

struct Point {
    x: i64;
    y: i64;
}

@[derive(Ord)]
struct Version {
    major: i64;
    name: String;
    stable: bool;
}

@[derive(Ord)]
enum Shape {
    Empty,
    Circle(u8),
    Named(String, [2]i32),
}

// Equal without regard to the case of 'a' and 'A'.
struct Letter {
    c: char;

    op ==(self: *Self, other: *Self) -> bool {
        return (self.c as u32 | 32) == (other.c as u32 | 32);
    }
}

// The higher number comes first.
struct Task {
    priority: i64;
    letter: Letter;

    op <=>(self: *Self, other: *Self) -> Ordering {
        return other.priority <=> self.priority;
    }
}

struct Pair![A, B] {
    a: A;
    b: B;
}

op Pair![A: Ord, B].<=>(self: *Self, other: *Self) -> Ordering {
    return self.a <=> other.a;
}

packed struct Bits {
    low: u3;
    high: u5;
}

fun largest![T: Ord + Copy](values: []T) -> T {
    var best = values[0];
    for v <- values {
        if best < v {
            best = v;
        }
    }
    return best;
}

fun position![T: Eq](values: []T, wanted: *T) -> i64 {
    for i, v <- values {
        if v == wanted.* {
            return i as i64;
        }
    }
    return -1;
}

fun main() {
    const p = Point.{ x: 1, y: 2 };
    const q = Point.{ x: 1, y: 3 };
    println(f"{p == p} {p == q} {p != q} {p == Point.{ x: 1, y: 2 }}");

    const old = Version.{ major: 1, name: String("b"), stable: false };
    const new = Version.{ major: 1, name: String("c"), stable: false };
    const done = Version.{ major: 1, name: String("b"), stable: true };
    println(f"{old < new} {old >= new} {old < done} {done < new} {old == old}");
    println(f"{old <=> new} {new <=> old} {old <=> old} {3 <=> 4} {"b" <=> "a"}");

    const empty = Shape.Empty;
    const small = Shape.Circle(200);
    const named = Shape.Named(String("x"), [1, 2]);
    const later = Shape.Named(String("x"), [1, 3]);
    println(f"{empty < small} {small < named} {named < later} {named == later}");
    println(f"{small == Shape.Circle(200)} {small == Shape.Circle(201)} {later > named}");

    println(f"{Letter.{ c: 'a' } == Letter.{ c: 'A' }} {Letter.{ c: 'a' } != Letter.{ c: 'b' }}");
    const urgent = Task.{ priority: 9, letter: Letter.{ c: 'a' } };
    const later_task = Task.{ priority: 1, letter: Letter.{ c: 'A' } };
    println(f"{urgent < later_task} {urgent == later_task}");
    println(f"{urgent == Task.{ priority: 9, letter: Letter.{ c: 'A' } }}");

    const a = Pair![i64, f64].{ a: 1, b: 2.0 };
    const b = Pair![i64, f64].{ a: 2, b: 1.0 };
    println(f"{a < b} {a == b} {largest([a, b]).a}");

    println(f"{Bits.{ low: 7, high: 1 } == Bits.{ low: 7, high: 1 }} {Bits.{ low: 7, high: 1 } == Bits.{ low: 7, high: 2 }}");
    println(f"{[1, 2] == [1, 2]} {[1, 2] < [1, 3]} {(1, "a") == (1, "b")} {(1, "a") < (1, "b")}");
    const list: []i64 = [1, 2, 3];
    const start: []i64 = [1, 2];
    println(f"{start < list} {list == start} {list[0..2] == start}");

    const some: Option![i64] = Option.Some(3);
    const none: Option![i64] = Option.None;
    println(f"{some == some} {some == none} {none == none}");
    println(f"{position([p, q], q.&)} {largest(["pear", "fig"])}");
    println(f"{false < true} {true <=> false} {1.5 == 1.5}");
}
