//@ rule: type.tuple
fun main() {
    var t = ((1, "a"), (2.5, (true, 'x')));
    println(f"{t.0.0} {t.0.1} {t.1.1.0} {t.1.1.1}");
    t.0.0 += 4;
    t.1.1.1 = 'y';
    println(f"{t}");
}
