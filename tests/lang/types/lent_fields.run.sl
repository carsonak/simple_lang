//@ rule: op.hash
// The fields of a struct are resolved before all types are declared, `A...` before `String`.
import std.collections;
struct AByName { ages: collections.HashMap![String, i64]; seen: collections.HashSet![String]; }
struct AKey { name: Name; }
struct Name { text: String; pub fun new(text: String) -> Self { return Name.{ text: move text }; } }
enum AChoice { Map(collections.HashMap![String, i64]), Nothing }
fun main() {
    var all = AByName.{ ages: collections.HashMap![String, i64](), seen: collections.HashSet![String]() };
    _ = all.ages.insert(String("Ada"), 36);
    _ = all.seen.insert(String("Ada"));
    println(f"{all.ages["Ada"]} {all.seen.contains("Ada")} {all.seen.contains("Bob")}");
    var ages = collections.HashMap![String, i64]();
    _ = ages.insert(String("Ada"), 36);
    const choice = AChoice.Map(move ages);
    match choice { Map(found) => { println(found["Ada"]); } Nothing => {} }
    const key = AKey.{ name: Name(String("n")) };
    println(key.name.text);
}
