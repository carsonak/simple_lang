//@ rule: number.bits
@[noinline]
fun rot(x: u64, n: u64) -> u64 {
    return x.rotl(n) ^ x.rotr(n);
}
// CHECK: define {{.*}}i64 @_.rot(
// CHECK: call i64 @llvm.fshl.i64(
// CHECK: call i64 @llvm.fshr.i64(
// CHECK: ret i64
fun main() { println(f"{rot(1, 3)}"); }
