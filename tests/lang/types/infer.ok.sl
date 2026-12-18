//@ rule: generic.infer
fun make![T]() -> Option![T] { return Option.None; }
fun f() {
    const _a: Option![i64] = Option.None;
    const _b = Option![i64].None;
    const _c = make![i64]();
}
