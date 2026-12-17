//@ rule: test.check
fun text(s: String) -> String { return s; }
@[test]
fun own_function_comes_first() -> Result![(), str] {
    return if check(false) { yield Result.Ok(()); } else { yield Result.Err("not mine"); };
}
