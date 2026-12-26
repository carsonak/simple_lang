//@ rule: coroutine.spawn
//@ flags: -O2
// Yield-free memory-writing loops inside coroutines are outlined into noinline helpers with
// noalias parameters so coroutine frame allocation does not force reloading Vec headers.
import std.collections;

@[noinline]
fun mark_local(n: i64) -> i64 {
    var list = collections.Vec![u8](cap: n as usize);
    for _ <- 0..n { list.push(0 as u8); }
    for i <- 0..n { list[i as usize] = 1 as u8; }
    var total = 0;
    for i <- 0..n { total += list[i as usize] as i64; }
    return total;
}

@[noinline]
fun mark_param(list: *mut collections.Vec![u8], n: i64) -> i64 {
    for i <- 0..n { list[i as usize] = 1 as u8; }
    return list.len() as i64;
}

fun main() {
    var buf = collections.Vec![u8](cap: 16);
    for _ <- 0..16 { buf.push(0 as u8); }
    const a = cor mark_local(16);
    const b = cor mark_param(buf.&mut, 16);
    println(f"{wait a} {wait b}");
}

// Both coroutine functions outline their yield-free write loop into a noalias helper.
// CHECK: define internal {{.*}} @"_.mark_local$coro.loop.chunk"({{.*}}noalias
// CHECK: define internal {{.*}} @"_.mark_param$coro.loop.chunk"({{.*}}noalias
