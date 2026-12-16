//@ rule: module.private
import bank;
fun main() {
    var a = bank.Account("me");
    println(f"{a.owner} {a.balance()} {bank.total(a.&, a.&)} {bank.RATE + 1}");
    a.owner = "you";
    bank.rob(a.&mut);
    println(f"{a.owner} {a.balance()}");
    // A value of a private type can be passed on, through names that are public.
    const c: bank.Cents = bank.entry(7);
    println(f"{bank.value(c)}");
    const s = bank.State.Closed;
    println(match s { bank.State.Open => "open", bank.State.Closed => "closed" });
}
