//@ rule: coroutine.spawn
//@ flags: -O1
// A variable keeps its value when a loop after it runs zero times, also when the
// loop stands in another one and leaves in several ways.
@[noinline]
fun after(n: i64, m: i64) -> i64 {
    var sum = 7;
    var last = -1;
    var text = "none";
    for i <- 0..n { sum += i; last = i; text = "some"; }
    var rows = 0;
    for r <- 0..m {
        var found = -3;
        for i <- 0..n {
            if i == r { found = i; break; }
            if i > 100 { return -100; }
        }
        rows += found;
    }
    return sum * 1000 + last * 100 + rows * 10 + text.len() as i64;
}

fun main() {
    println(f"{after(0, 0)} {wait cor after(0, 0)}");
    println(f"{after(0, 2)} {wait cor after(0, 2)}");
    println(f"{after(3, 2)} {wait cor after(3, 2)}");
    println(f"{after(9000, 200)} {wait cor after(9000, 200)}");
}
