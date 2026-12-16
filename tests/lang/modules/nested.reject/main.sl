//@ rule: module.own
//@ rule: generic.interface
import shapes;
import shapes.flat;
struct Dot { x: i64; }
struct Square { side: i64; }
fun main() {
    println(f"{shapes.describe(Dot.{ x: 1 }.&)}"); //~ S0008
    const a: flat.Square = Square.{ side: 1 }; //~ S0010
    println(f"{solid.SIDES}"); //~ S0006
    println(f"{shapes.flat.SIDES}"); //~ S0030
}
