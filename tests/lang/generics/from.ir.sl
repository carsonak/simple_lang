//@ rule: generic.length
//@ flags: -O1
// Arrays of any length share the code that does the work.
import std.collections;
@[noinline] fun three(a: [3]i64) -> usize { return collections.HashSet.from(a).len(); }
@[noinline] fun many(a: [300]i64) -> usize { return collections.HashSet.from(a).len(); }
fun main() { println(three([1, 2, 3]) + many([7; 300])); }
// CHECK-COUNT-1: define {{.*}}HashSet__i64.from_items
// CHECK-NOT: define {{.*}}HashSet__i64.from_items
