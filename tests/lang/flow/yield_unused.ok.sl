//@ rule: flow.yield_unused
fun f(c: bool) {
    const _d = :out { if c { yield :out 1; } yield 2; };
    const _e = if c { yield 1; } else { yield 2; };
    _ = if c { yield 1; } else { yield 2; };
}
