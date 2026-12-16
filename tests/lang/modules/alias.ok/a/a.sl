import b as other;
import std.core as base;
pub struct Pair { pub x: i64; }
pub fun one() -> i64 { return other.two() - 1; }
pub fun none() -> base.Option![i64] { return base.Option.None; }
