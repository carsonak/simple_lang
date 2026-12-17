//@ rule: interface.methods
import std.core;
interface Same { fun same(self: *Self, other: *Self) -> bool; }
interface Made { fun made() -> i64; }
interface Taken { fun take(self: Self); }
interface Open { fun open![T](self: *Self, x: T); }
fun a(x: *Same) {} //~ S0063
fun b(x: *Made) {} //~ S0063
fun c(x: core.Owned![Taken]) {} //~ S0063
fun d(x: *mut Open) {} //~ S0063
