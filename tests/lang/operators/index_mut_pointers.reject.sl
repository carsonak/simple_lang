//@ rule: op.place
import std.collections;
type Row = collections.Vec![i64];
struct Point { x: i64; }
fun through_shared(all: *collections.Vec![*mut Row]) { all[0].push(1); } //~ S0005
fun taken(all: *collections.Vec![*mut Row]) { const row = all[0]; row.push(1); } //~ S0005
fun field(all: *collections.Vec![*mut Point]) { all[0].x = 1; } //~ S0005
