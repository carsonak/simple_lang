//@ rule: flow.return
//@ rule: flow.no_value
fun sign(x: i64) -> i64 { if x < 0 { return -1; } else if x > 0 { return 1; } else { return 0; } }
fun forever() -> i64 { for { } }
fun nothing(x: i64) { if x > 0 { return; } }
