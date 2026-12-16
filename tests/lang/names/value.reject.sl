//@ rule: name.value
import std.core;
enum Color { Red, }
struct Point { x: i64; }
struct Box![T] { x: T; }
fun f() {
    const a = println;      //~ S0047
    const b = Region;       //~ S0047
    const c = Color;        //~ S0047
    const d = core;         //~ S0047
    const e = core.Option;  //~ S0047
    const s = Option;  //~ S0047
    const g = Box;  //~ S0047
    const n = 5;
    n(3);                   //~ S0013
    core(3);                //~ S0013
}
