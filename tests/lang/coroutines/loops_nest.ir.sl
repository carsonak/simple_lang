//@ rule: coroutine.wait
//@ flags: -O0
// Which loops of a coroutine ask whether to yield.
@[noinline]
fun nest(rows: i64, columns: i64) -> i64 {
    var total = 0;
    for r <- 0..rows {
        for c <- 0..columns { total = total ^ (r * c); }
    }
    return total;
}

@[noinline]
fun few_of_many(columns: i64) -> i64 {
    var total = 0;
    for r <- 0..4 {
        for c <- 0..columns { total = total ^ (r * c); }
    }
    return total;
}

@[noinline]
fun short_inside(rows: i64) -> i64 {
    var total = 0;
    for r <- 0..rows {
        for c <- 0..4 { total = total ^ (r * c); }
    }
    return total;
}

@[noinline]
fun only_short(x: i64) -> i64 {
    var total = 0;
    for c <- 0..4 { total = total ^ (x * c); }
    return total;
}

fun main() {
    const a = cor nest(3, 4);
    const b = cor few_of_many(5);
    const c = cor short_inside(6);
    const d = cor only_short(7);
    println(f"{wait a} {wait b} {wait c} {wait d}");
}

// Both loops of a nest.
// CHECK-LABEL: define {{.*}}nest$coro.resume{{"?}}(
// CHECK-COUNT-2: call {{.*}}@slang_rt_coro_should_yield(
// CHECK-NOT: @slang_rt_coro_should_yield(
// CHECK: {{^}}}

// A loop with few turns too, when it contains another one.
// CHECK-LABEL: define {{.*}}few_of_many$coro.resume{{"?}}(
// CHECK-COUNT-2: call {{.*}}@slang_rt_coro_should_yield(
// CHECK-NOT: @slang_rt_coro_should_yield(
// CHECK: {{^}}}

// An inner loop with few, short turns counts for the turn of the outer one.
// CHECK-LABEL: define {{.*}}short_inside$coro.resume{{"?}}(
// CHECK-COUNT-1: call {{.*}}@slang_rt_coro_should_yield(
// CHECK-NOT: @slang_rt_coro_should_yield(
// CHECK: {{^}}}

// CHECK-LABEL: define {{.*}}only_short$coro.resume{{"?}}(
// CHECK-NOT: @slang_rt_coro_should_yield(
// CHECK: {{^}}}
