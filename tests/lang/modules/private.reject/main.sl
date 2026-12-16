//@ rule: module.private
import bank;
const HALF = bank.RATE / 2; //~ S0051
struct Holder { entry: bank.Entry; } //~ S0051
fun audit![T: bank.Audited](x: *T) -> i64 { return x.audit(); } //~ S0051
fun peek![T](p: *bank.Pair![T]) -> *T { return p.second.&; } //~ S0051
fun main() {
    const c: bank.Cents = 4; //~ S0051
    bank.log("x"); //~ S0051
    const f = bank.log; //~ S0051
    const s = bank.State.Open; //~ S0051
    var a = bank.Account("me");
    a.cents = 1000; //~ S0051
    println(f"{a.owner} {a.cents}"); //~ S0051
    a.set(3); //~ S0051
    const e = bank.Account.empty(); //~ S0051
    const l = bank.Account.{ owner: "you", cents: 3 }; //~ S0051
    const v = bank.Vault(3); //~ S0051
    const p = bank.Pair(1, 2);
    println(f"{p.first} {p.second}"); //~ S0051
    println(f"{bank.RATE}"); //~ S0051
}
