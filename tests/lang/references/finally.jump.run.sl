//@ rule: ref.change
//@ rule: flow.finally
fun by_break() -> i64 {
    var s = f"text {1}";
    var last: usize = 0;
    :outer for {
        for { const r = s[..]; last = r.len(); break :outer; } finally { s = f"longer text {2}"; }
    }
    println(f"{last} {s}");
    return 1;
}
// Nothing leads out of the loop but the `return`.
fun by_return(n: *mut i64) -> i64 { for { return n.*; } finally { n.* = 3; } }
fun nested(n: *mut i64) -> i64 {
    for { for { return n.*; } finally { n.* *= 10; } } finally { n.* += 1; }
}
fun by_error(s: *mut String) -> Result![i64, i64] {
    for {
        const r = s[..];
        const bad: Result![i64, i64] = Result.Err(r.len() as i64);
        return Result.Ok(bad?);
    } finally { s.* = f"changed {3}"; }
}
fun main() {
    println(by_break());
    var n = 1;
    println(by_return(n.&mut));
    println(nested(n.&mut));
    println(n);
    var s = String("four");
    println(by_error(s.&mut));
    println(s);
}
