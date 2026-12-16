const RATE = 5;
struct Entry { cents: i64; }
enum State { Open, Closed }
interface Audited { fun audit(self: *Self) -> i64; }
type Cents = i64;
fun log(text: str) { println(text); }
pub struct Account {
    pub owner: str;
    cents: i64;
    pub fun new(owner: str) -> Self { return Account.{ owner: owner, cents: 0 }; }
    fun set(self: *mut Self, cents: i64) { self.cents = cents; }
    fun empty() -> Self { return Account("nobody"); }
    pub fun cent(self: *Self) -> i64 { return self.cents; }
}
pub struct Vault { code: i64; fun new(code: i64) -> Self { return Vault.{ code: code }; } }
pub struct Pair![T] { pub first: T; second: T; pub fun new(a: T, b: T) -> Self { return Pair![T].{ first: a, second: b }; } }
