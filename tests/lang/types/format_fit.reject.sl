//@ rule: format.fit
struct P { x: i64; }
fun show![T](x: T) { println(f"{x:.2f}"); } //~ S0058
fun main() {
    const n = 5; const t = "text"; const x = 1.5; const big: bigint = 7;
    println(f"{n:.2f}");      //~ S0058
    println(f"{n:.2}");       //~ S0058
    println(f"{n:e}");        //~ S0058
    println(f"{big:s}");      //~ S0058
    println(f"{t:.2f}");      //~ S0058
    println(f"{t:x}");        //~ S0058
    println(f"{t:+}");        //~ S0058
    println(f"{t:08}");       //~ S0058
    println(f"{String(t):d}"); //~ S0058
    println(f"{x:x}");        //~ S0058
    println(f"{x:#}");        //~ S0058
    println(f"{n:#}");        //~ S0058
    println(f"{n:<08}");      //~ S0058
    println(f"{n:0}");        //~ S0058
    println(f"{x:.2r}");      //~ S0058
    println(f"{true:d}");     //~ S0058
    println(f"{'c':x}");      //~ S0058
    println(f"{P.{ x: 1 }:x}"); //~ S0058
    println(f"{n:p}");        //~ S0058
    println(f"{P.{ x: 1 }:p}"); //~ S0058
    show("a");
}
