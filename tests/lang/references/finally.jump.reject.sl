//@ rule: ref.change
//@ rule: flow.finally
// Every way out of a loop runs its `finally`, which may change what is still in use.
fun by_break() {
    var s = f"a text on the heap {1}";
    var r: str = "";
    :outer for { for { r = s[..]; break :outer; } finally { s = f"another text {2}"; } }
    println(r); //~ S0042
}
fun by_continue() {
    var s = f"a text on the heap {1}";
    var r: str = "";
    :outer for _ <- 0..2 { for { r = s[..]; continue :outer; } finally { s = f"another text {2}"; } }
    println(r); //~ S0042
}
fun by_return(s: *mut String) -> str {
    for { return s[..]; } finally { s.* = f"another text {2}"; } //~ S0042
}
fun by_yield() {
    var s = f"a text on the heap {1}";
    const r: str = :out { for { yield :out s[..]; } finally { s = f"another text {2}"; } };
    println(r); //~ S0042
}
fun main() {
    by_break();
    by_continue();
    var s = String("x");
    println(by_return(s.&mut));
    by_yield();
}
