//@ rule: generic.infer
fun make![T]() -> Option![T] { return Option.None; }
fun f() {
    const a: Option![i64] = Option.None;
    const b = Option![i64].None;
    const c = make![i64]();
}
