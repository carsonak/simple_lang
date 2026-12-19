//@ rule: number.bits
fun main() {
    const a: u64 = 0b1011_0000;
    println(f"{a.trailing_zeros()} {a.leading_zeros()} {a.count_ones()}");
    const zero: u8 = 0;
    println(f"{zero.trailing_zeros()} {zero.leading_zeros()} {zero.count_ones()}");
    const neg: i16 = -1;
    println(f"{neg.trailing_zeros()} {neg.leading_zeros()} {neg.count_ones()}");
    const odd: u3 = 4;
    println(f"{odd.leading_zeros()} {odd.trailing_zeros()}");
}
