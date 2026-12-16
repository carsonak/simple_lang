//@ rule: trap.power
fun pow(a: i64, n: i64) -> i64 { return a ** n; }
fun pow8(a: i8, n: i8) -> i8 { return a ** n; }
fun wide(a: i128, n: i128) -> i128 { return a ** n; }
fun unsigned(a: u64, n: u64) -> u64 { return a ** n; }
fun big(a: bigint, n: bigint) -> bigint { return a ** n; }
fun big_small(a: bigint, n: i8) -> bigint { return a ** n; }
fun main() {
    println(f"{pow(3, 4)} {pow(0, 0)} {pow(-2, 63)} {pow(2, 62)} {2.0 ** -1.0}");
    println(f"{pow8(-3, 3)} {pow8(-2, 7)} {pow8(-1, 127)}");
    println(f"{wide(3, 70)}");
    println(f"{unsigned(1, 18446744073709551615)}");
    println(f"{big(3, 70)} {big(-1, 18446744073709551617)} {big(0, 0)} {big_small(-2, 3)}");
}
