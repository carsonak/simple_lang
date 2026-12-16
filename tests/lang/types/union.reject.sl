//@ rule: union.value
//@ rule: match.type
fun f(u: Union![i64, str], b: bool) {
    const a: Union![i64, str] = b; //~ S0010
    match u { x: bool => {} _ => {} } //~ S0027
}
