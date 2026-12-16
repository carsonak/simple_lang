//@ rule: drop.scope
//@ rule: move.needed
//@ rule: module.order
// Owned values go from one module to another and back. Each is destroyed once, where
// its owner's life ends.
import files;
import files.pool;

fun main() {
    const a = files.open("a");
    {
        const b = files.open("b");
        println(f"in block: {a.name()}{b.name()}");
    }
    var held = pool.Pool();
    held.keep(files.open("c"));
    held.keep(files.open("d"));
    const back = held.give_back();
    println(f"back: {(move back).unwrap_or(files.open("none")).name()}");
    pool.close_all(move held);
    println("end");
}
