//@ rule: fun.constructor
import std.collections;
struct Point { x: i64; y: i64; }
struct Pair![A, B] { a: A; b: B; }
fun f() {
    _ = Point(1);      //~ S0016
    _ = Point(1, 2);   //~ S0016
    _ = Pair();        //~ S0022
    _ = collections.Vec![i64].new();  //~ S0046
    _ = Point.new();   //~ S0046
    _ = Region.new();  //~ S0046
    _ = Region(3);          //~ S0016
    _ = Chan();        //~ S0022
    _ = Task(3);       //~ S0022
}
