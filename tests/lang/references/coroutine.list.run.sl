//@ rule: ref.coroutine

// Tasks that borrow a parameter can be collected in a list.
import std.collections;

fun plus(base: *i64, x: i64) -> i64 { return base.* + x; }

fun part(numbers: []i64, from: usize, to: usize) -> i64 {
    var sum = 0;
    for n <- numbers[from..to] { sum += n; }
    return sum;
}

fun all(base: *i64) -> i64 {
    var tasks = collections.Vec![Task![i64]]();
    for x <- 0..3 { tasks.push(cor plus(base, x)); }
    return total(move tasks);
}

fun sum_of(numbers: []i64) -> i64 {
    var tasks = collections.Vec![Task![i64]]();
    for i <- 0 as usize..4 { tasks.push(cor part(numbers, i * 2, i * 2 + 2)); }
    return total(move tasks);
}

fun total(tasks: collections.Vec![Task![i64]]) -> i64 {
    var sum = 0;
    for task <- move tasks { sum += wait move task; }
    return sum;
}

fun main() {
    const base = 10;
    println(all(base.&));
    println(sum_of([1, 2, 3, 4, 5, 6, 7, 8]));
}
