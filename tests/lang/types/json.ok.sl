//@ rule: json.derive
import std.json;
struct Point { x: i64; name: str; }
fun f(p: *Point) -> Result![String, json.JsonError] { return json.encode(p); }
