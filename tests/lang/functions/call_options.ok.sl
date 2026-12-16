//@ rule: fun.options
fun f(n: i64) -> String { return f"{n}"; }
fun g() -> usize {
    const a = f@(region: active_region())(1);
    region r {
        const b = f@(region: r)(2);
        return a.len() + b.len();
    }
}
