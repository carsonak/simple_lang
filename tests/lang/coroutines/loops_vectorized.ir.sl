//@ rule: coroutine.spawn
//@ flags: -O2
// `cor` runs a copy of `sum` that asks whether to yield, although `sum` never waits.
// The copy is as fast as the function: vectorized, and nothing of the loop's state
// goes through memory. The function itself has no questions.
@[noinline]
fun sum(n: i64) -> i64 {
    var total = 0;
    for i <- 0..n { total = total.wrapping_add(i ^ 12345); }
    return total;
}

fun main() {
    const t = cor sum(100_000);
    println(f"{sum(100_000)} {wait t}");
}

// CHECK-LABEL: define {{.*}} @{{[^ ]*}}sum(
// CHECK-NOT: slang_rt_coro_should_yield
// CHECK: vector.body
// CHECK-NOT: slang_rt_coro_should_yield
// CHECK: {{^}}}
// CHECK-LABEL: define {{.*}} @{{[^ ]*}}sum$coro.resume{{"?}}(
// CHECK: vector.body{{[^:]*}}:
// CHECK-NOT: {{store|load}}
// CHECK: br i1
// CHECK: call {{.*}}@slang_rt_coro_should_yield(
