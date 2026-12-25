//@ rule: generic.arity
//@ rule: union.value
type Both![T] = (T, T);
type Text = str;
struct Point { x: i64; y: i64; }
fun main() {
    const pair: Both![Both![i64]] = ((1, 2), (3, 4));
    const text: Text = "a";
    const point = .{ x: 1, y: 2 };
    const u: Union![i64, str] = 5;
    println(f"{pair.1.0} {text} {point.y} {match u { n: i64 => n, _: str => 0 }}");
}
