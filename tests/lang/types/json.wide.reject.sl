//@ rule: json.derive
// JSON is written from 'i64' and 'u64'; a wider integer would lose its upper bits.
import std.json;
struct Wide { n: i65; }
struct Huge { n: u128; }
fun f(p: *Wide) -> Result![String, json.JsonError] { return json.encode(p); } //~ S0031
fun g(p: *Huge) -> Result![String, json.JsonError] { return json.encode(p); } //~ S0031
