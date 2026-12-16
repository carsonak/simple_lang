pub fun total() -> i64 {
    const p = Pair.{ x: 1 }; //~ S0006
    return helper() + //~ S0006
        limit; //~ S0006
}
