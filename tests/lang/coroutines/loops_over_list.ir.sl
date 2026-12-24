//@ rule: coroutine.spawn
//@ flags: -O0
// Loops that add to a list or read it ask after a stretch of turns, not after each one:
// the functions of `Vec` are short, although `push` sometimes needs more memory.
import std.collections;

@[noinline]
fun fill(n: i64) -> i64 {
    var list = collections.Vec![i64]();
    for i <- 0..n { list.push(i); }
    return list.len() as i64;
}

@[noinline]
fun sum(list: *collections.Vec![i64], n: i64) -> i64 {
    var total = 0;
    for i <- 0..n { total = total.wrapping_add(list[i as usize]); }
    return total;
}

fun main() {
    const list = collections.Vec![i64]();
    const a = cor fill(5);
    const b = cor sum(list.&, 0);
    println(f"{wait a} {wait b}");
}

// The stretch ends at `stop`, a limit nearer than the loop's own.
// CHECK-LABEL: define {{.*}}fill$coro.resume{{"?}}(
// CHECK: %stop = phi i64
// CHECK: icmp slt i64 {{.*}}, %stop
// CHECK: {{^}}}

// CHECK-LABEL: define {{.*}}sum$coro.resume{{"?}}(
// CHECK: %stop = phi i64
// CHECK: icmp slt i64 {{.*}}, %stop
// CHECK: {{^}}}
