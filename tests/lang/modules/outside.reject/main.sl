//@ rule: fun.outside
import shapes;
fun Square.twice(self: *Self) -> i64 { return self.area() * 2; }  //~ S0049
fun main() {}
