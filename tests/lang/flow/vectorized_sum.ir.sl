//@ flags: -O2
// An optimised build vectorizes a simple loop, as Clang would.
@[noinline]
fun sum(values: []i64) -> i64 {
    var total = 0;
    for value <- values { total += value; }
    return total;
}
// CHECK: define {{.*}} @_.sum(
// CHECK: vector.body
// CHECK: {{^}}}
fun main() { println(sum([1, 2, 3, 4, 5])); }
