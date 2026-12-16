/// Reads the JSON file on the command line three times.
import std.core;
import std.env;
import std.fs;
import std.json;

fun main() {
    const path = env.arg(1).unwrap_or("data.json");
    const text = fs.read_text(path).unwrap_or(String());
    for _ <- 0..3 {
        region r(cap: 1048576) {
            const value = json.parse@(region: r)(text.as_str()).unwrap_or(json.JsonValue.Null);
            match value {
                json.JsonValue.Array(items) => { println(f"{items.len()}"); }
                _ => { println("not an array"); }
            }
        }
    }
}
