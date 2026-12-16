//@ rule: trap.power
// Each power names its own line, though both use one helper.
fun first(a: i64, n: i64) -> i64 { return a ** n; }
fun second(a: i64, n: i64) -> i64 { return a ** n; }
fun main() { println(f"{first(1, 2)} {second(1, 2)}"); }
// CHECK-DAG: negative integer exponent{{.*}}power.ir.sl:3:
// CHECK-DAG: negative integer exponent{{.*}}power.ir.sl:4:
