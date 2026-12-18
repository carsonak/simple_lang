//@ rule: warn.case
//@ flags: --deny-warnings
// Acronyms are words; a trailing '_' stands beside a keyword.
struct JsonValue { text: str; }
enum Color { LightRed, }
pub interface Shape { fun area(self: *Self) -> i64; }
const MAX_DEPTH = 3;
fun read_all![T](x: T) -> T { return move x; }
// The names of another language are kept.
extern "C" fun getpid() -> i32;
fun main() {
    const user_name = "ada";
    const type_ = 1;
    println(user_name);
    println(read_all(MAX_DEPTH) + type_);
    println(Color.LightRed == Color.LightRed);
    println(JsonValue.{ text: "x" }.text);
}
