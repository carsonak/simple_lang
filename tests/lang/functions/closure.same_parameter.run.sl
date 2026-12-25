//@ rule: fun.closure
// A closure's parameter with the name of one of the function around it is another variable, with a
// type of its own.
fun show![T](first: i64, x: T) {
    _ = first;
    _ = x;
    const any = fun(x: Any) {
        match x { n: i64 => { println(f"number {n}"); } s: str => { println(f"text {s}"); } _ => { println("something else"); } }
    };
    any("hello");
    const either = fun(x: Union![i64, str]) {
        match x { n: i64 => { println(f"number {n}"); } s: str => { println(f"text {s}"); } }
    };
    either(4);
    either("union");
}
fun main() { show![i64](1, 5); }
