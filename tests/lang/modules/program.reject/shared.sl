fun shared() -> i64 { return wrong(); }

fun wrong() -> i64 { return "text"; } //~ S0010
