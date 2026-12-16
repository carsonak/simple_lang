pub const RATE = 5;
const START = 100;
struct Entry { cents: i64; }
pub interface Audited { fun audit(self: *Self) -> i64; }
type Amount = Entry;
pub type Cents = Amount;
pub enum State { Open, Closed }
pub struct Account {
    pub owner: str;
    cents: i64;
    pub fun new(owner: str, cents: i64 = 100) -> Self { return Account.{ owner: owner, cents: cents }; }
    pub fun balance(self: *Self) -> i64 { return self.cents; }
    // Private, but it makes the type fit the interface.
    fun audit(self: *Self) -> i64 { return self.cents / RATE; }
}
pub fun entry(cents: i64) -> Cents { return Entry.{ cents: cents }; }
pub fun value(e: Cents) -> i64 { return e.cents; }
/// Reads private fields for any caller, whatever the type.
pub fun total![T: Audited](a: *Account, x: *T) -> i64 { return a.cents + x.audit(); }
