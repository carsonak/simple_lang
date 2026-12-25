//@ rule: region.move_out
//@ flags: -O0
// A function that cannot keep its argument gets it where it is: nothing is copied to the heap.
import std.core;

fun some(text: String) -> core.Option![String] { return core.Option.Some(text); }

fun shorter(text: String) -> String { return text; }

fun by_name(n: i64) -> usize {
    var length: usize = 0;
    region r {
        const made = some(f"a text that needs memory {n}").map(shorter);
        length = (move made).unwrap_or(String()).len();
    }
    return length;
}

fun by_closure(n: i64) -> usize {
    var length: usize = 0;
    region r {
        const made = some(f"a text that needs memory {n}");
        length = (move made).map(fun[n](text: String) -> usize { return text.len() + n as usize; }).unwrap_or(0);
    }
    return length;
}

fun by_any_closure(n: i64, change: fun(String) -> String) -> usize {
    var length: usize = 0;
    region r {
        const made = some(f"a text that needs memory {n}").map(change);
        length = (move made).unwrap_or(String()).len();
    }
    return length;
}

// CHECK: define {{.*}} @_.by_any_closure(
// CHECK: %reloc
// CHECK: {{^}}}
// CHECK: define {{.*}} @_.by_closure(
// CHECK-NOT: %reloc
// CHECK: {{^}}}
// CHECK: define {{.*}} @_.by_name(
// CHECK-NOT: %reloc
// CHECK: {{^}}}
fun main() { println(f"{by_name(1)} {by_closure(1)} {by_any_closure(1, shorter)}"); }
