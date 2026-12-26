//@ rule: fun.list
import std.collections;

interface Shape { fun area(self: *Self) -> i64; }
fun bad_iface(...shapes: Shape) {} //~ S0062

fun sum(...numbers: i64) -> i64 {
    var total = 0;
    for n <- numbers { total += n; }
    return total;
}
fun plain(a: i64, b: i64) -> i64 { return a + b; }
fun with_req(a: i64, ...xs: i64) -> i64 { return a + sum(...xs); }
fun first![T: Copy](...xs: T) -> T { return xs[0]; }
fun keep(...xs: i64) -> []i64 { return xs; }
fun leaks() -> []i64 { return keep(1, 2); } //~ S0041

interface VariadicIface {
    fun add(self: *mut Self, ...xs: i64);
}
struct MissingDots {
    fun add(self: *mut Self, xs: []i64) {}
}
fun use_variadic![T: VariadicIface](x: *mut T) { x.add(1); }

interface SliceIface {
    fun add(self: *mut Self, xs: []i64);
}
struct ExtraDots {
    fun add(self: *mut Self, ...xs: i64) {}
}
fun use_slice![T: SliceIface](x: *mut T) { x.add([1]); }

struct BadOp {
    x: i64;
    op +(self: *Self, ...other: *Self) -> Self { return BadOp.{ x: self.x }; } //~ S0060
}

fun main() {
    const arr = [1, 2];
    const xs: []i64 = arr[..];
    const strs = ["a", "b"];
    var v = collections.Vec![i64]();
    v.push(1);

    _ = sum(1, ...arr);            //~ S0016
    _ = sum(...arr, 1);            //~ S0016
    _ = sum(...arr, ...arr);       //~ S0016
    _ = plain(...arr);             //~ S0016
    _ = with_req(...arr);          //~ S0016
    _ = sum(xs);                   //~ S0010
    _ = sum(arr);                  //~ S0010
    _ = sum(...v);                 //~ S0010
    _ = sum(...strs);              //~ S0010
    _ = sum(numbers: xs);          //~ S0056
    _ = first();                   //~ S0022

    var md = MissingDots.{};
    use_variadic(md.&mut);         //~ S0008
    var ed = ExtraDots.{};
    use_slice(ed.&mut);            //~ S0008
}
