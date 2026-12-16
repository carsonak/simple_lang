//@ rule: syntax.label
fun f() -> i64 {
    :outer for i <- 0..3 { for { break :outer; } }
    const a = :block { yield :block 1; };
    return :pick if true { yield :pick 1; } else { yield :pick 2; };
}
