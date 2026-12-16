//@ rule: json.derive
import std.json;
struct Bad { f: fun() -> i64; }
fun f(p: *Bad) -> Result![String, json.JsonError] { return json.encode(p); } //~ S0031
