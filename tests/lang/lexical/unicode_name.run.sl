//@ rule: lex.unicode_name
struct Punkt { x: i64; }

fun größe(länge: i64) -> i64 { return länge * 2; }

fun main() {
    const 计数器 = größe(21);
    const Δt = 3;
    const カウント = Punkt.{ x: 7 };
    println(f"{计数器} {Δt} {カウント.x}");
}
