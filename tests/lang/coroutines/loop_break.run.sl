//@ rule: coroutine.same_result
//@ matrix: workers=1,4 level=0,1,2,3

/// The first number from `from` that `by` divides, and the rounds it took.
fun find(from: i64, end: i64, by: i64) -> (i64, i64) {
    yield;
    var found = -1;
    var rounds = 0;
    for i <- from..end {
        if i % by == 0 { found = i; break; }
        rounds += 1;
    }
    return (found, rounds);
}

fun skip_odd(n: i64) -> i64 {
    yield;
    var sum = 3;
    for i <- 0..n {
        if i % 2 == 1 { continue; }
        if sum > 1000 { break; }
        sum += i;
    }
    return sum;
}

fun show(from: i64, end: i64, by: i64) {
    const t = cor find(from, end, by);
    const a = wait t;
    const b = find(from, end, by);
    println(f"find {from} {end} {by}: {a.0} {a.1}, {b.0} {b.1}");
}

/// `break` in the first round, later, never, and with no round at all.
fun main() {
    show(12, 100, 6);
    show(13, 100, 6);
    show(1, 5, 6);
    show(5, 5, 5);
    for n <- [0, 1, 10, 100000] {
        const t = cor skip_odd(n);
        println(f"skip {n}: {wait t} {skip_odd(n)}");
    }
}
