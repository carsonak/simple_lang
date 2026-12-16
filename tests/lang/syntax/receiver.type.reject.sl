//@ rule: syntax.receiver
struct Square { side: i64; fun area(self: i64) -> i64 { return self; } }  //~ P0001
