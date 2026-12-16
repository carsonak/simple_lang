//@ rule: json.derive
import std.json;
import std.core;
struct Bad { f: fun() -> i64; }
fun f(p: *Bad) -> core.Result![String, json.JsonError] { return json.encode(p); } //~ S0031
