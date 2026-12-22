//@ rule: coroutine.same_result
//@ matrix: workers=1,4 level=0,1,2,3

struct Range { low: i64; high: i64; }

/// Several variables of different types are used after the loop, one of them is
/// only read in it, and one is changed before, in, and after it.
fun summary(n: i64) -> String {
    yield;
    var count: u8 = 5;
    var sum = 1.5;
    var is_even = true;
    var last = "none";
    var range = Range.{ low: 100, high: -100 };
    var before = n * 2;
    const step = n + 1;
    for i <- 0..n {
        count += 1;
        sum += 0.5;
        is_even = not is_even;
        last = if i % 2 == 0 { yield "even"; } else { yield "odd"; };
        if i < range.low { range.low = i; }
        if i > range.high { range.high = i; }
        before += step;
    }
    before -= 1;
    return f"{count} {sum} {is_even} {last} {range.low} {range.high} {before} {step}";
}

/// The second loop starts from what the first one left.
fun two_loops(n: i64, m: i64) -> i64 {
    yield;
    var a = 1;
    var b = 1;
    for _ <- 0..n { const next = a + b; a = b; b = next; }
    yield;
    for _ <- 0..m { b -= a; a += 1; }
    return a * 1000 + b;
}

fun main() {
    for n <- [0, 1, 2, 9] {
        const t = cor summary(n);
        println(f"{n}: {wait t}");
        println(f"{n}: {summary(n)}");
    }
    for n <- [0, 1, 10] {
        for m <- [0, 1, 3] {
            const t = cor two_loops(n, m);
            println(f"{n} {m}: {wait t} {two_loops(n, m)}");
        }
    }
}
