//@ rule: lex.format
fun main() {
    const n = 255;
    println(f"{{{n:x}}} {f"{n}"} {1.5:.2f}");
}
