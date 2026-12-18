//@ rule: syntax.label
fun f() -> i64 {
    :outer for _i <- 0..3 { for { break :outer; } }
    const _a = :block { yield :block 1; };
    return :pick if ON { yield :pick 1; } else { yield :pick 2; };
}
const ON = true;
