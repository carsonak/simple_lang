//@ rule: coroutine.spawn
//@ flags: -O0
// A function whose loops nothing starts as a coroutine has no copy for that.
@[noinline]
fun only_called(n: i64) -> i64 {
    var total = 0;
    for i <- 0..n { total += i; }
    return total;
}

fun started() -> i64 { yield; return 1; }

fun main() {
    const t = cor started();
    println(f"{only_called(5)} {wait t}");
}

// CHECK-NOT: only_called$coro
// CHECK: define {{.*}}only_called{{"?}}(
// CHECK-NOT: only_called$coro
