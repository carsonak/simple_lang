//@ rule: chan.close
fun main() {
    var capacity = 1;
    capacity -= 1; // a channel without room passes values from hand to hand
    const ch = Chan![i64](cap: capacity);
    ch.close();
}
