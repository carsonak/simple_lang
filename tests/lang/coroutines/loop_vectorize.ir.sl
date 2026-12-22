//@ flags: -O2
// Outlined counted loop inside a suspending coroutine vectorizes; plain function has no yield check.
@[noinline]
fun sum_plain(n: i64) -> i64 {
    var total = 0;
    for i <- 0..n { total = total.wrapping_add(i ^ 12345); }
    return total;
}

@[noinline]
fun sum_coro(n: i64) -> i64 {
    yield;
    var total = 0;
    for i <- 0..n { total = total.wrapping_add(i ^ 12345); }
    return total;
}

// CHECK: define {{.*}} @_.sum_plain(
// CHECK-NOT: slang_rt_coro_should_yield
// CHECK: {{^}}}
// CHECK: vector.body
fun main() {
    const t = cor sum_coro(10000);
    println(f"{sum_plain(10000)} {wait t}");
}
