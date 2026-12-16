//@ rule: json.derive
import std.json;
import std.core;
struct Point { x: i64; name: str; }
fun f(p: *Point) -> core.Result![String, json.JsonError] { return json.encode(p); }
