//@ rule: op.hash
import std.collections;
import std.core;

struct Point { x: i64; y: i64; }

// Holds a String, so it cannot be copied, and is looked up through a pointer.
struct User { name: String; id: u32; }

enum Key { Number(i64), Word(String), Pair(u8, [2]u16), Nothing }

// Letters without regard to their case.
struct Word {
    text: str;

    op ==(self: *Self, other: *Self) -> bool {
        return self.text.len() == other.text.len() and lower(self.text) == lower(other.text);
    }
    op hash(self: *Self, h: *mut core.Hasher) {
        h.add(lower(self.text).&);
    }
}

// A name that is also looked up by its text.
struct Name {
    text: String;

    op borrow(self: *Self) -> str { return self.text as str; }
}

fun lower(text: str) -> String {
    var out = String();
    for b <- text.as_bytes() {
        out.push_char((if b >= 65 and b <= 90 { yield b + 32; } else { yield b; }) as char);
    }
    return out;
}

fun count![K: Eq + Hash](counts: *mut collections.HashMap![K, i64], key: K) {
    const known = match counts.get(core.lent(key.&)) { Option.Some(n) => n.*, Option.None => 0, };
    _ = counts.insert(move key, known + 1);
}

fun hash![T: Hash](value: *T) -> u64 {
    var h = core.Hasher();
    h.add(value);
    return h.finish();
}

fun main() {
    var points = collections.HashMap![Point, str]();
    _ = points.insert(Point.{ x: 1, y: 2 }, "a");
    _ = points.insert(Point.{ x: 2, y: 1 }, "b");
    println(f"{points.get(Point.{ x: 2, y: 1 }).unwrap_or("none".&).*} {points.contains(Point.{ x: 0, y: 0 })}");

    var users = collections.HashSet![User]();
    _ = users.insert(User.{ name: String("ann"), id: 1 });
    const ann = User.{ name: String("ann"), id: 1 };
    const other = User.{ name: String("ann"), id: 2 };
    println(f"{users.contains(ann.&)} {users.contains(other.&)} {users.remove(ann.&)} {users.len()}");

    var keys = collections.HashMap![Key, i64]();
    count(keys.&mut, Key.Number(5));
    count(keys.&mut, Key.Word(String("five")));
    count(keys.&mut, Key.Word(String("five")));
    count(keys.&mut, Key.Pair(1, [2, 3]));
    count(keys.&mut, Key.Nothing);
    count(keys.&mut, Key.Nothing);
    const five = Key.Word(String("five"));
    println(f"{keys.len()} {keys.get(five.&).unwrap_or(0.&).*} {keys.get(Key.Pair(1, [2, 4]).&).is_none()}");

    var words = collections.HashMap![Word, i64]();
    count(words.&mut, Word.{ text: "Tree" });
    count(words.&mut, Word.{ text: "tREE" });
    println(f"{words.len()} {words.get(Word.{ text: "tree" }).unwrap_or(0.&).*}");

    var ages = collections.HashMap![String, i64]();
    _ = ages.insert(String("bob"), 30);
    const bob = String("bob");
    println(f"{ages.get("bob").unwrap_or(0.&).*} {ages.get(bob as str).unwrap_or(0.&).*} {ages.contains("eve")}");
    var names = collections.HashMap![Name, i64]();
    _ = names.insert(Name.{ text: String("kim") }, 7);
    println(f"{names.get("kim").unwrap_or(0.&).*} {Name.{ text: String("a") } < Name.{ text: String("b") }}");

    var list = collections.Vec![i64]();
    list.push(1);
    list.push(2);
    var same = collections.Vec![i64](cap: 99);
    same.push(1);
    same.push(2);
    println(f"{list == same} {list == [1, 2]} {list != [1, 3]} {hash(list.&) == hash(same.&)}");
    println(f"{hash(("ab", "c").&) == hash(("a", "bc").&)} {hash((1, 2).&) == hash((2, 1).&)}");
    const big = 1 as u128 << 100;
    println(f"{hash(big.&) == hash((0 as u128).&)} {hash(String("x").&) == hash("x".&)}");
}
