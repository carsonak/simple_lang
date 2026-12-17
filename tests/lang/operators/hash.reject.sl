//@ rule: op.hash
import std.collections;
import std.core;

struct Measure { value: f64; }

struct Word {
    text: str;
    op ==(self: *Self, other: *Self) -> bool { return self.text.len() == other.text.len(); }
}

struct User { name: String; id: u32; }

struct Name {
    text: String;
    op borrow(self: *Self) -> str { return self.text as str; }
    op hash(self: *Self, h: *mut core.Hasher) {}                   //~ S0061
    op ==(self: *Self, other: *Self) -> bool { return true; }      //~ S0061
}

struct Wrong {
    n: i64;
    op borrow(self: *Self) -> i64 { return self.n; }               //~ S0060
}

struct Wrong2 {
    n: i64;
    op hash(self: *Self) -> u64 { return self.n as u64; }          //~ S0060
}

fun main() {
    _ = collections.HashMap![Measure, i64]();  //~ S0008
    _ = collections.HashMap![Word, i64]();     //~ S0008
    _ = collections.HashSet![*i64]();          //~ S0008
    var users = collections.HashSet![User]();
    _ = users.contains(User.{ name: String("a"), id: 1 }); //~ S0010
    var ages = collections.HashMap![String, i64]();
    _ = ages.get(5);                           //~ S0010
    _ = String("a") == 5;                      //~ S0028
}
