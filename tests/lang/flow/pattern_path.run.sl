//@ rule: match.pattern
//@ rule: match.type
import std.core;
enum Light { Red, Green }
type Lamp = Light;
type Read![T] = Result![T, str];
fun a(x: Light) -> i64 { return match x { Lamp.Red => 1, Light.Green => 2 }; }
fun b(x: Option![i64]) -> i64 { return match x { core.Option.Some(n) => n, Option.None => 0 }; }
fun c(x: Read![i64]) -> i64 { return match x { Read.Ok(n) => n, Result.Err(_) => -1 }; }
fun main() { println(f"{a(Light.Red)} {b(Option.Some(5))} {c(Result.Ok(7))}"); }
