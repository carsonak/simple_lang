//@ rule: generic.arity
//@ rule: union.value
struct Point { x: i64; }
enum Light { Red }
type Text = str;
type Both![T] = (T, T);
fun one() -> i64 { return 1; }
fun main() {
    var p: Point![i64]; //~ S0009
    var n: i64![str]; //~ S0009
    var l: Light![str] = Light.Red; //~ S0009
    println(one![bool]()); //~ S0009
    var a: Text![i64] = "a"; //~ S0009
    var b: Both = (1, 2); //~ S0009
    const p2 = .{ x: 1, x: 2 }; //~ S0017
    const u: Union![i64, i64] = 5; //~ S0001
}
