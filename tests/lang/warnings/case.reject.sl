//@ rule: warn.case
//@ flags: --deny-warnings
struct json_value { Text: str; } //~ W0005 W0005
enum Color { light_red, } //~ W0005
interface shape { fun Area(self: *Self) -> i64; } //~ W0005 W0005
const max_depth = 3; //~ W0005
fun ReadAll![t](x: t) -> t { return move x; } //~ W0005 W0005
fun main() {
    const userName = "ada"; //~ W0005
    println(userName);
    println(ReadAll(max_depth));
    println(Color.light_red == Color.light_red);
    println(json_value.{ Text: "x" }.Text);
}
