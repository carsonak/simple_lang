//@ rule: match.generic
// An instance keeps only the arm that applies: no test is left in its code.
fun kind![T](x: T) -> i64 {
    return match x {
        _: i64 => 1,
        _: bool => 2,
        _ => 3,
    };
}

pub fun use_it() -> i64 {
    return kind(true);
}

fun main() {
    println(use_it());
}
// CHECK-LABEL: define {{.*}}@"_.kind!bool"(
// CHECK-NOT: icmp
// CHECK-NOT: switch
// CHECK: store i64 2
// CHECK: ret i64
