//@ flags: -O2
// Outlined counted loop inside a suspending coroutine vectorizes; plain function has no yield check.
@[noinline]
fun sum_plain(values: []i64) -> i64 {
    var total = 0;
    for i <- 0..values.len() { total += values[i]; }
    return total;
}

@[noinline]
fun sum_coro(values: []i64) -> i64 {
    yield;
    var total = 0;
    for i <- 0..values.len() { total += values[i]; }
    return total;
}

// CHECK: define {{.*}} @_.sum_plain(
// CHECK-NOT: slang_rt_coro_should_yield
// CHECK: {{^}}}
// CHECK: vector.body
fun main() {
    const arr = [1, 2, 3, 4, 5, 6, 7, 8];
    const t = cor sum_coro(arr);
    println(f"{sum_plain(arr)} {wait t}");
}
