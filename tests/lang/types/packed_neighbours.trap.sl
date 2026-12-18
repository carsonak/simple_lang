//@ rule: struct.packed
//@ trap: RT0016
// `+=` past the field's limit stops the program in a checked build, rather
// than spilling into the next field.
packed struct P { left: u5; a: u3; right: u2; }
fun main() {
    var p = P.{ left: 31, a: 7, right: 3 };
    p.a += 1;
    println(p.right);
}
