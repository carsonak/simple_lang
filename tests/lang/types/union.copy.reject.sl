//@ rule: union.value
// A union can be copied only if each of its members can.
import std.sync;
fun twice![T: Copy](v: T) -> (T, T) { return (v, v); }
fun main() {
    const plain: Union![i64, bool] = 1;
    _ = twice(plain);
    const u: Union![i64, sync.Atomic![i64]] = 1;
    _ = twice(u); //~ S0008
}
