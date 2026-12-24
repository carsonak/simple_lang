//@ rule: target.feature
//@ processor: x86_64
@[target_feature("sse2")]
fun with_sse2() -> i64 {
    if target_has("sse2") {
        return 42;
    }
    return 0;
}

@[unsafe]
fun main() {
    if target_has("neon") {
        // Never on this processor, so the branch is dropped before its types are checked.
        _ = this_identifier_does_not_exist;
    }
    const ok = cpu_has("sse2") or cpu_has("neon");
    println(f"{ok} {with_sse2()}");
}
