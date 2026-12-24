//@ rule: coroutine.same_result
//@ rule: coro.spawn
//@ matrix: workers=1,4 level=0,2,3
// A closure sees the same captured values whether it is called or started. One that loops or waits
// has a coroutine of its own, which once took them from the wrong place.
import std.sync;

struct Point { x: i64; y: i64; }

fun adder(step: i64) -> fun() -> i64 {
    return fun[step]() -> i64 {
        var sum = 0;
        for _ <- 0..3 { sum += step; }
        return sum;
    };
}

fun main() {
    const step = 5;
    const loops = fun[step](times: i64) -> i64 {
        var sum = 0;
        for _ <- 0..times { sum += step; }
        return sum;
    };
    println(f"{loops(3)} {wait cor loops(3)}");
    println(f"{adder(7)()} {wait cor adder(7)()}");

    const table = [10, 20, 30];
    const point = Point.{ x: 1, y: 2 };
    const parts = fun[table, point]() -> i64 {
        var sum = point.x * 100 + point.y;
        for x <- table { sum += x; }
        return sum;
    };
    println(f"{parts()} {wait cor parts()}");

    const name = f"name {step}";
    const lent = name.&;
    const reads = fun[lent]() -> usize {
        var sum: usize = 0;
        for _ <- 0..2 { sum += lent.len(); }
        return sum;
    };
    println(f"{reads()} {wait cor reads()}");

    const shared = sync.Arc(sync.Mutex(1));
    const counts = fun[move shared]() -> i64 {
        for _ <- 0..10 { shared.lock().* += 1; }
        return shared.lock().*;
    };
    println(f"{counts()} {wait cor counts()}");

    // Waits, and outlives the variable that held it.
    const numbers = Chan![i64](cap: 2);
    const answer = {
        const asks = fun[numbers, step]() -> i64 { return <-numbers + <-numbers + step; };
        yield cor asks();
    };
    numbers <- 1;
    numbers <- 2;
    println(wait answer);
}
