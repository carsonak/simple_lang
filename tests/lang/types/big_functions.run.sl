//@ rule: big.parts
fun main() {
    const two = bigfloat.from_i64(2, 30);
    println(f"{two.sqrt():.20f}");
    println(f"{two.exp():.20f}");
    println(f"{two.ln():.20f}");
    println(f"{bigfloat.from_i64(1024, 30).log2()} {bigfloat.from_i64(1000, 30).log10()}");
    println(f"{bigfloat.from_i64(81, 30).log(bigfloat.from_i64(3, 30))}");
    limits(two);
}
fun limits(two: bigfloat) {
    var large = two;
    var small = bigfloat.from_i64(1, 30) / two;
    for _ <- 0..30 {
        large = large * large;
        small = small * small;
    }
    println(f"{large > two} {small > 0 as bigfloat}");
    println(f"{small * small * small == 0 as bigfloat}");
}
