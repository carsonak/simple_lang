//@ rule: coroutine.lock
//@ matrix: workers=1,2,4
import std.sync;
struct Account { balance: sync.Mutex![i64]; turns: sync.Mutex![i64]; }
fun pay_in(account: *Account, times: i64) {
    for i <- 0..times {
        var balance = account.balance.lock();
        const before = balance.*;
        if i % 16 == 0 { yield; } // the others have to wait meanwhile
        balance.* = before + 1;
    }
}
// Two locks at a time are fine; it is the same lock twice that is not.
fun pay_in_and_count(account: *Account, times: i64) {
    for _ <- 0..times {
        var turns = account.turns.lock();
        account.balance.lock().* += 1;
        turns.* += 1;
    }
}
struct Farewell { text: str; fun drop(self: *mut Self) { println(self.text); } }
/// Says when it has begun: a task that is cancelled before never runs.
fun wait_for_lock(lock: *sync.Mutex![i64], begun: Chan![i64]) {
    const _noted = Farewell.{ text: "gave up" };
    begun <- 1;
    const _guard = lock.lock();
    println("never here");
}
fun main() {
    const account = Account.{ balance: sync.Mutex(0), turns: sync.Mutex(0) };
    const a = cor pay_in(account.&, 1000); const b = cor pay_in(account.&, 1000);
    const c = cor pay_in_and_count(account.&, 1000);
    wait a; wait b; wait c;
    // One after the other: both at once would be the reverse of the order above.
    print(f"{account.balance.lock().*} ");
    println(account.turns.lock().*);

    // A coroutine that is cancelled while it waits leaves the queue.
    {
        const _held = account.turns.lock();
        const begun = Chan![i64]();
        const stuck = cor wait_for_lock(account.turns.&, begun.dup());
        _ = <-begun;
        yield;
        stuck.cancel();
    }
    println(f"{account.turns.lock().*}");
}
