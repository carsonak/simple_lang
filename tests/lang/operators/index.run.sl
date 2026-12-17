//@ rule: op.place
import std.collections;
struct Grid {
    cells: collections.Vec![i64];
    width: usize;
    fun at(self: *Self, p: (usize, usize)) -> usize { return p.0 + p.1 * self.width; }
    op [](self: *Self, p: (usize, usize)) -> *i64 { return self.cells[self.at(p)].&; }
    op []mut(self: *mut Self, p: (usize, usize)) -> *mut i64 { const i = self.at(p); return self.cells[i].&mut; }
    op [..](self: *Self, from: usize, to: usize) -> []i64 { println(f"read {from} {to}"); return self.cells[from..to]; }
    op [..]mut(self: *mut Self, from: usize, to: usize) -> []mut i64 { println(f"write {from} {to}"); return self.cells[from..to]; }
    fun len(self: *Self) -> usize { return self.cells.len(); }
}
struct Person { name: String; marks: [3]i64; }
fun fill(xs: []mut i64, v: i64) { for var i = 0; i < xs.len() as i64; i += 1 { xs[i] = v; } }
fun total(xs: []i64) -> i64 { var t = 0; for x <- xs { t += x; } return t; }
fun through(v: *mut collections.Vec![i64], g: *[2]i64) { v[0] += g[1]; }
fun next(n: *mut usize) -> usize { n.* += 1; return n.* - 1; }
fun main() {
    var v = collections.Vec![i64]();
    for var i = 0; i < 5; i += 1 { v.push(i * i); }
    println(f"{v[2]} {v[v.len() - 1]}");
    v[1] = v[2] + 10;
    v[v.len() - 1] -= 1;
    const i = 3;
    v[i].&mut.* = 100;
    through(v.&mut, [5, 7].&);
    println(f"{v[..]} {v[1..3]} {v[3..].len()} {v[..2]}");
    fill(v[1..3], 0);
    v[3..][0] = 8;
    println(f"{v[..]} {total(v[..])}");

    // Once each, also where the operator is called for both reading and writing.
    var n: usize = 0;
    v[next(n.&mut)] += 1;
    println(f"{n} {v[0]}");

    var people = collections.Vec![Person]();
    people.push(Person.{ name: String("ann"), marks: [1, 2, 3] });
    people[0].name.push_str("ika");
    people[0].marks[1] = 9;
    fill(people[0].marks[2..], 4);
    println(f"{people[0].name} {people[0].marks}");
    people[0].name = String("bo");
    println(people[0].name);

    var rows = collections.Vec![collections.Vec![String]]();
    rows.push(collections.Vec![String]());
    rows[0].push(String("x"));
    rows[0][0].push_str("y");
    println(f"{rows[0][0]} {rows[0].len()}");

    var g = Grid.{ cells: collections.Vec![i64](), width: 2 };
    for var k = 0; k < 4; k += 1 { g.cells.push(k); }
    g[(1, 1)] = g[(1, 0)] + 40;
    println(f"{g[(1, 1)]} {total(g[..])}");
    fill(g[2..], 1);
    println(total(g[..3]));
    println(String("hello")[1..3]);
}
