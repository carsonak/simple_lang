//@ rule: move.use_after
//@ rule: move.needed
import files;
import files.pool;
fun main() {
    const a = files.open("a");
    var held = pool.Pool();
    held.keep(a); //~ S0023
    held.keep(move a);
    println(a.name()); //~ S0012
    pool.close_all(move held);
    _ = held.give_back(); //~ S0012
}
