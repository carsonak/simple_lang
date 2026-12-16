//@ rule: fun.main
//@ exit: 1
fun main() -> Result![(), str] { return Result.Err("failed"); }
