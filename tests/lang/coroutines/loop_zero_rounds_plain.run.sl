//@ rule: coroutine.same_result
//@ matrix: workers=1 level=0,1,2,3

fun sum_after(n: i64) -> i64 {
    var sum = 7;
    for i <- 0..n { sum += i; }
    return sum;
}

/// The loop of `loop_zero_rounds` in a function that no coroutine runs.
fun main() {
    println(f"{sum_after(0)} {sum_after(5)}");
}
