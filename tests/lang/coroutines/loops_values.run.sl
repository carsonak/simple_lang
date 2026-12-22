//@ rule: coroutine.spawn
// What a loop leaves behind is the same in a coroutine as in a plain call, for
// zero, one and many turns. The compiler cuts the loops of coroutines into
// stretches of 8,192 turns, so the counts lie around that number too.
// `loops_zero_turns` looks at the case of zero turns at -O1.

@[noinline]
fun several(n: i64) -> [4]i64 {
    var sum = 7;
    var last = -1;
    var odd = 100;
    var flip = false;
    for i <- 0..n {
        sum += i;
        last = i;
        if i % 2 == 1 { odd += 1; }
        flip = not flip;
    }
    return [sum, last, odd, if flip { yield 1; } else { yield 0; }];
}

@[noinline]
fun with_break(n: i64) -> [4]i64 {
    var seen = 3;
    var at = -5;
    for i <- 0..n {
        if i * i > 2_000_000 { at = i; break; }
        if i % 3 == 0 { continue; }
        seen += i;
    } then { at = -7; }
    return [seen, at, 0, 0];
}

@[noinline]
fun with_return(n: i64) -> [4]i64 {
    var product: i64 = 1;
    for i <- 0..n {
        product = product.wrapping_mul(i + 3) ^ i;
        if i == 9000 { return [product, i, 1, 0]; }
    }
    return [product, n, 2, 0];
}

fun digit(i: i64, bad: i64) -> Result![i64, str] {
    return if i == bad { yield Result.Err("bad"); } else { yield Result.Ok(i % 10); };
}

fun digits(n: i64, bad: i64) -> Result![i64, str] {
    var sum = 40;
    for i <- 0..n { sum += digit(i, bad)?; }
    return Result.Ok(sum);
}

@[noinline]
fun with_try(n: i64) -> [4]i64 {
    const good = match digits(n, -1) { Result.Ok(v) => v, Result.Err(_) => -1, };
    const bad = match digits(n, 8192) { Result.Ok(v) => v, Result.Err(e) => -(e.len() as i64), };
    return [good, bad, 0, 0];
}

@[noinline]
fun nested(n: i64) -> [4]i64 {
    var total = 11;
    var inner_last = -2;
    var rows = 0;
    for i <- 0..n % 131 {
        for j <- 0..i % 7 { total += i * j; inner_last = j; }
        for var k = i; k > 0; k = k / 2 { total ^= k; }
        rows += 1;
    }
    return [total, inner_last, rows, 0];
}

@[noinline]
fun long_inner(n: i64) -> [4]i64 {
    var total = 0;
    var before = 5;
    for i <- 0..3 {
        const kept = total * 2 + i;
        for j <- 0..n { total = total.wrapping_add(j ^ i); }
        before = kept;
    }
    return [total, before, 0, 0];
}

@[noinline]
fun counting_down(n: i64) -> [4]i64 {
    var steps = 0;
    var lowest = 1_000_000;
    for i <- (n..-1).by(-3) { steps += 1; lowest = i; }
    var x = n;
    var halvings = 0;
    for x > 1 { x = x / 2; halvings += 1; }
    return [steps, lowest, x, halvings];
}

@[noinline]
fun wide_values(n: i64) -> [4]i64 {
    var pair = (1, 2.5);
    var text = "none";
    for i <- 0..n {
        pair = (pair.0 + i, pair.1 * 0.5 + 1.0);
        if i == 8192 { text = "passed"; }
    }
    return [pair.0, (pair.1 * 1000.0) as i64, text.len() as i64, 0];
}

@[noinline]
fun waits_too(n: i64) -> [4]i64 {
    var sum = 1;
    var turns = 0;
    for i <- 0..n {
        if i % 4096 == 0 { yield; }
        sum += i;
        turns += 1;
    }
    yield;
    for i <- 0..n { sum ^= i + turns; }
    return [sum, turns, 0, 0];
}

fun compare(name: str, n: i64, plain: [4]i64, started: [4]i64) {
    for i <- 0..4 {
        if plain[i] != started[i] {
            println(f"{name}({n})[{i}]: {plain[i]} in a call, {started[i]} in a coroutine");
        }
    }
}

fun main() {
    const counts = [0, 1, 2, 63, 1024, 8191, 8192, 8193, 20_000, 100_000];
    for n <- counts {
        compare("several", n, several(n), wait cor several(n));
        compare("with_break", n, with_break(n), wait cor with_break(n));
        compare("with_return", n, with_return(n), wait cor with_return(n));
        compare("with_try", n, with_try(n), wait cor with_try(n));
        compare("nested", n, nested(n), wait cor nested(n));
        compare("long_inner", n, long_inner(n), wait cor long_inner(n));
        compare("counting_down", n, counting_down(n), wait cor counting_down(n));
        compare("wide_values", n, wide_values(n), wait cor wide_values(n));
        compare("waits_too", n, waits_too(n), wait cor waits_too(n));
    }
    const zero = wait cor several(0);
    const many = wait cor several(8193);
    println(f"{zero[0]} {zero[1]} {zero[2]} {zero[3]}");
    println(f"{many[0]} {many[1]} {many[2]} {many[3]}");
}
