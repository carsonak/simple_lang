/// @file
/// @brief Language rules that need std or a compiled program.

#include <catch2/catch_test_macros.hpp>
#include "../support/temp_dir.hpp"

#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>
#include <string>

#include "slang/driver/driver.hpp"
#include "std_program.hpp"

using namespace slang::driver;
using namespace slang::support;

TEST_CASE("Invalid indexes, slices, and divisors stop the program",
          "[driver][e2e][safety]")
{
    // A trap aborts, which the shell reports as 134.
    const auto stops = [](const std::string& body) {
        return run_std_program("slang_trap_test",
                               "fun main() -> i32 { " + body + " }\n") == 134;
    };
    CHECK(stops("var a = [1, 2, 3]; var i = 3; return a[i] as i32;"));
    CHECK(stops("var a = [1, 2, 3]; var i = -1; a[i] = 9; return 0;"));
    CHECK(stops("var a = [1, 2, 3]; const s = a[0..]; var i = 7; "
                "return s[i] as i32;"));
    CHECK(stops("var a = [1, 2, 3]; var n = 9; return a[0..n].len() as i32;"));
    CHECK(stops("var a = [1, 2, 3]; var n = 2; return a[n..1].len() as i32;"));
    CHECK(stops("const s = \"abc\"; var n = 4; return s[n..].len() as i32;"));
    CHECK(stops("var d = 0; return (5 / d) as i32;"));
    CHECK(stops("var d: u8 = 0; return (5 % d) as i32;"));

    CHECK(run_std_program("slang_arith_edge_test", R"SL(fun main() -> i32 {
    var min: i8 = -128;
    var minus: i8 = -1;
    if min.checked_div(minus).is_some() or min % minus != 0 { return 1; }
    var one: i64 = 1;
    var far: i64 = 70;
    var back: i64 = -1;
    if one << far != 0 or one >> far != 0 or one << back != 0 { return 2; }
    var neg: i64 = -8;
    if neg >> far != -1 { return 3; }
    var small: u8 = 255;
    var eight: u8 = 8;
    if small >> eight != 0 or small << eight != 0 { return 4; }
    small <<= eight;
    if small != 0 { return 5; }
    var a = [1, 2, 3];
    var end = 3;
    if a[end..].len() != 0 or a[0..end].len() != 3 { return 6; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("Unit values can be passed, stored, and returned like any other",
          "[driver][std][e2e]")
{
    CHECK(run_std_program("slang_std_unit_test", R"SL(import std.core;
struct Pair![A, B] { a: A; b: B; }
fun id![T](x: T) -> T { return x; }
fun noop(x: (), n: i64) -> i64 { return n; }
fun f(ok: bool) -> core.Result![(), str] { if ok { return core.Result.Ok(()); } return core.Result.Err("e"); }
fun main() -> i64 {
    const u = id(());
    const p = Pair![(), i64].{ a: (), b: 4 };
    const t = ((), 3);
    const g: fun((), i64) -> i64 = noop;
    const h = fun(x: (), n: i64) -> i64 { return n; };
    f(false).unwrap_or(());
    if not f(true).ok().is_some() or f(false).ok().is_some() { return 1; }
    return p.b * 10000 + t.1 * 1000 + noop(u, 2) * 100 + g((), 1) * 10 + h((), 5) - 43215;
}
)SL") == 0);
}

TEST_CASE("Byte strings, repeated arrays, counted loops, and bigint bit operators",
          "[driver][e2e][language]")
{
    CHECK(run_std_program("slang_language_pieces_test", R"SL(fun sum(s: []u8) -> i64 {
    var total: i64 = 0;
    for b <- s { total += b as i64; }
    return total;
}
fun main() -> i32 {
    const raw = b"A\x00\xff";
    if raw.len() != 3 or sum(raw) != 320 { return 1; }

    var zeros = [0 as u8; 4096];
    zeros[4095] = 7;
    if zeros.len() != 4096 or sum(zeros[..]) != 7 { return 2; }
    const sevens = [7; 3];
    if sevens.len() != 3 or sevens[0] + sevens[2] != 14 { return 3; }
    const empty = [1; 0];
    if empty.len() != 0 { return 4; }

    var seen: i64 = 0;
    for i <- 0..5 { seen = seen * 10 + i; }
    if seen != 1234 { return 5; }
    var n: u8 = 253;
    var count = 0;
    for i <- n..255 { count += i as i64; }
    if count != 507 { return 6; }
    for _ <- 5..5 { return 7; }
    for _ <- 3..-3 { return 8; }
    var last: i32 = 0;
    for i <- -2..2 { if i == 0 { continue; } last = i as i32; }
    if last != 1 { return 9; }

    var big: bigint = 1;
    var hundred: bigint = 100;
    var high = big << hundred;
    if high >> hundred != 1 or (high | 5) & 7 != 5 { return 10; }
    if (high ^ high) != 0 or ~big != -2 { return 11; }
    var minus: bigint = -9;
    var one: bigint = 1;
    if minus >> one != -5 { return 12; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("Writes through []mut T reach the lent array",
          "[driver][e2e][language]")
{
    CHECK(run_std_program("slang_mut_slice_test", R"SL(import std.collections;

fun fill![T](s: []mut T, value: T) {
    for i <- 0..s.len() { s[i] = value; }
}

fun sum(s: []i64) -> i64 {
    var total = 0;
    for x <- s { total += x; }
    return total;
}

fun main() -> i32 {
    var a = [1, 2, 3, 4];
    fill(a[1..3], 10);
    if sum(a[..]) != 25 { return 1; }
    fill(a[..], 2);
    if sum(a[..]) != 8 { return 2; }

    var v = collections.Vec![i64]();
    v.push(1);
    v.push(2);
    fill(v[..], 7);
    if sum(v[..]) != 14 { return 3; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("Module constants keep their value and type",
          "[driver][e2e][language]")
{
    CHECK(run_std_program("slang_const_array_test", R"SL(const N = 4;
const T: [3]u32 = [1, 2, 0xFFFFFFFF];
const Z = [0 as u8; 4096];
const F: [N]f32 = [1, 2.5, 3, 4];
const W: [2]str = ["a", "bc"];
const E: [0]i64 = [];
const X: f64 = 1;
const R: bigrat = 3;
const G: bigfloat = 1.5;
const H: bigfloat = 2;

fun sum(s: []u32) -> i64 {
    var total: i64 = 0;
    for v <- s { total += v as i64; }
    return total;
}

fun first_two() -> []u32 { return T[0..2]; }

fun main() -> i32 {
    var i: usize = 2;
    if T[i] != 0xFFFFFFFF or T.len() != 3 { return 1; }
    if sum(T[..]) != 3 + 0xFFFFFFFF or sum(T[1..]) != 2 + 0xFFFFFFFF { return 2; }
    if sum(first_two()) != 3 { return 3; }
    var copy = Z;
    copy[9] = 9;
    if copy[9] != 9 or Z[9] != 0 or Z.len() != 4096 { return 4; }
    if F[1] != 2.5 or F[0] != 1.0 or X != 1.0 { return 5; }
    if W[1] != "bc" or E.len() != 0 { return 6; }
    var sum_big = G + H;
    if sum_big != 3.5 or R != 3 { return 7; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("A String owns its text and is lent as str", "[driver][e2e][string]")
{
    CHECK(run_std_program("slang_string_test", R"SL(import std.collections;

struct Person { name: String; age: i64; }

fun greet(name: str) -> i64 { return name.len() as i64; }
fun grow(s: *mut String) { s.push_str("!!"); }
fun tag(n: i64) -> String { return f"t{n}"; }
fun make(n: i64) -> String {
    var out = String("n=");
    out.push_str("x");
    for _ <- 0..n { out.push_char('é'); }
    return out;
}

fun main() -> i32 {
    var s = String();
    if s.len() != 0 or s[..] != "" { return 1; }
    s.push_str("hello");
    s.push_char(' ');
    const twice = String(s as str);
    s.push_str(twice as str);
    if s != "hello hello " or "hello hello " != s { return 2; }
    grow(s.&mut);
    if s.len() != 14 or greet(s as str) != 14 or (s as []u8)[13] != '!' as u8 { return 3; }
    const m = make(20);
    if m.len() != 43 { return 4; }
    var p = Person.{ name: String("ann"), age: 3 };
    p.name.push_str("a");
    if p.name != "anna" { return 5; }
    match s {
        "nope" => { return 6; }
        _ => {}
    }
    match p.name {
        "anna" => {}
        _ => { return 7; }
    }
    var names = collections.Vec![String]();
    names.push(String("a"));
    names.push(make(1));
    const moved = names.pop().unwrap_or(String());
    if moved.len() != 5 { return 8; }
    var table = collections.HashMap![str, i64]();
    _ = table.insert("key", 1);
    const k = String("key");
    if not table.contains(k as str) { return 9; }
    s.clear();
    if s.len() != 0 { return 10; }
    const made = make(3);
    const view: str = made as str;
    const tail = made[..][1..];
    const bytes = made as []u8;
    if view.len() != 9 or tail.len() != 8 or bytes.len() != 9 { return 12; }
    var r = 0;
    region tmp {
        var inner = String("in region");
        for _ <- 0..100 { inner.push_str("0123456789"); }
        r = inner.len() as i64;
    }
    if r != 1009 { return 11; }
    var built = f"a{1}";
    built.push_str(tag(2) as str);
    if built != "a1t2" or greet(f"{built}!" as str) != 5 { return 13; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("Values moved out of a region block are copied out of it",
          "[driver][std][e2e][region]")
{
    CHECK(run_std_program("slang_relocate_test", R"SL(import std.core;
import std.collections;

struct Person { name: String; tags: collections.Vec![String]; }

fun person(i: i64) -> Person {
    region r {
        var tags = collections.Vec![String]();
        tags.push(f"tag{i}");
        return Person.{ name: f"p{i}", tags: move tags };
    }
}
fun check(p: *Person) -> bool {
    return p.name == "p7" and p.tags.len() == 1 and p.tags[..][0] == "tag7";
}
fun maybe(ok: bool) -> core.Result![i64, String] {
    if ok { return core.Result.Ok(1); }
    return core.Result.Err(String("bad thing"));
}
fun inner(out: *mut String) -> core.Result![i64, String] {
    region r {
        out.* = f"stored {1}";
        _ = maybe(false)?;
    }
    return core.Result.Ok(0);
}

fun fill(out: *mut collections.Vec![i64]) {
    region r {
        var v = collections.Vec![i64]();
        v.push(4);
        out.* = move v;
    }
}

fun main() -> i32 {
    var out = String();
    region r {
        const t = f"hello{5}";
        out = move t;
    }
    if out != "hello5" { return 1; }

    const s = region r { const t = f"hi{5}"; yield t; };
    if s != "hi5" { return 2; }

    const v = region r {
        var names = collections.Vec![String]();
        for i <- 0..20 { names.push(f"n{i}"); }
        var table = collections.HashMap![String, String]();
        for i <- 0..20 { _ = table.insert(f"k{i}", f"v{i}"); }
        var q = collections.Deque![String]();
        q.push_back(f"q");
        yield (move names, move table, move q);
    };
    if v.0.len() != 20 or v.0[..][19] != "n19" { return 3; }
    const hit = v.1.get("k13").unwrap_or(s.&);
    if hit.* != "v13" { return 4; }
    if v.2.len() != 1 { return 5; }

    const p = person(7);
    if not check(p.&) { return 6; }

    var held = String();
    match inner(held.&mut) {
        core.Result.Ok(_) => { return 7; }
        core.Result.Err(e) => { if e != "bad thing" { return 8; } }
    }
    if held != "stored 1" { return 9; }

    var filled = collections.Vec![i64]();
    fill(filled.&mut);
    if filled.len() != 1 { return 99; }

    // Two levels out, and into the middle one.
    var top = String();
    region a {
        var middle = String();
        region b {
            middle = f"m{1}";
            top = f"t{2}";
        }
        if middle != "m1" { return 10; }
    }
    if top != "t2" { return 11; }

    // Heap containers holding region strings are walked too.
    const held_list = region r {
        var list = collections.Vec![String]@(region: active_region())();
        list.push(f"x{1}");
        const opt = core.Option![collections.Vec![String]].Some(move list);
        yield opt;
    };
    match held_list {
        core.Option.Some(l) => { if l[..][0] != "x1" { return 12; } }
        core.Option.None => { return 13; }
    }
    return 0;
}
)SL") == 0);
}

TEST_CASE("Owned values build recursive types and leave regions",
          "[driver][std][e2e][region]")
{
    // A tree of Owned nodes is freed without leaks (LSan in debug builds),
    // and one built in a region is relocated when it is yielded out.
    CHECK(run_std_program("slang_owned_test", R"SL(import std.core;

struct Node {
    value: i64;
    name: String;
    left: core.Option![core.Owned![Node]];
    right: core.Option![core.Owned![Node]];
}

fun leaf(v: i64) -> Node {
    return Node.{ value: v, name: f"n{v}", left: core.Option![core.Owned![Node]].None, right: core.Option![core.Owned![Node]].None };
}

fun build(depth: i64, v: i64) -> Node {
    if depth == 0 { return leaf(v); }
    var n = leaf(v);
    n.left = core.Option![core.Owned![Node]].Some(core.Owned(build(depth - 1, v * 2)));
    n.right = core.Option![core.Owned![Node]].Some(core.Owned(build(depth - 1, v * 2 + 1)));
    return n;
}

fun sum(n: *Node) -> i64 {
    var total = n.value;
    match n.left { core.Option.Some(l) => { total += sum(l.*.&); } core.Option.None => {} }
    match n.right { core.Option.Some(r) => { total += sum(r.*.&); } core.Option.None => {} }
    return total;
}

fun main() -> i32 {
    const t = build(6, 1);
    if sum(t.&) != 8128 { return 1; }
    // Built in a region, then moved out of it.
    const kept = region r { const inner = build(4, 1); yield inner; };
    if sum(kept.&) != 496 { return 2; }
    var box = core.Owned(leaf(5));
    const old = box.replace(leaf(9));
    if old.value != 5 or box.value != 9 or box.name != "n9" { return 3; }
    const moved = move box;
    if moved.value != 9 { return 4; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("Graphs live in a region and may point at each other",
          "[driver][std][e2e][region][borrow]")
{
    CHECK(run_std_program("slang_ring_test", R"SL(import std.core;

struct Node {
    value: i64;
    next: core.Cell![core.Option![*Node]];
}

fun ring(r: *mut Region) -> *Node {
    const a = r.alloc(Node.{ value: 1, next: core.Cell(core.Option![*Node].None) });
    const b = r.alloc(Node.{ value: 2, next: core.Cell(core.Option![*Node].Some(a)) });
    a.next.set(core.Option![*Node].Some(b));
    return a;
}

struct Named { name: String; }

fun main() -> i32 {
    var total: i64 = 0;
    region r {
        const a = ring(r);
        var at = a;
        for _ <- 0..4 {
            total += at.value;
            match at.next.get() {
                core.Option.Some(n) => { at = n; }
                core.Option.None => { return 1; }
            }
        }
        // Values with destructors are destroyed with the region.
        const n = r.alloc(Named.{ name: f"node{total}" });
        if n.name != "node6" { return 2; }
    }
    if total != 6 { return 3; }
    // A stored pool reuses its memory; heap values moved in are freed with
    // each use (LSan reports them otherwise).
    var pool = Region();
    for _ <- 0..50 {
        region r(from: pool.&mut) {
            const s = String("on the heap");
            const n = r.alloc(Named.{ name: move s });
            if n.name.len() != 11 { return 4; }
        }
    }
    return 0;
}
)SL") == 0);
}

TEST_CASE("A stored Region is reused by every block that activates it",
          "[driver][std][e2e][region]")
{
    namespace fs = std::filesystem;
    const fs::path std_dir = SLANG_SOURCE_STD_DIR;

    // Builds and runs the program with `rounds` requests; returns how many
    // slabs regions took from the pool or the system.
    const auto slabs_for = [&](int rounds) -> long {
        const fs::path tmp =
            slang::test_support::unique_temp_dir(std::format("slang_pool_{}", rounds));
        std::error_code ec;
        fs::remove_all(tmp, ec);
        fs::create_directories(tmp, ec);
        std::ofstream(tmp / "main.sl") << std::format(R"SL(import std.core;
import std.collections;
import std.json;

struct Conn {{ pool: Region; served: i64; }}

fun make_pool() -> Region {{ return Region(cap: 4096); }}

fun serve(c: *mut Conn, body: str) -> i64 {{
    return region r(from: c.pool.&mut) {{
        const doc = json.parse@(region: r)(body).unwrap_or(json.JsonValue.Null);
        var names = collections.Vec![String]();
        for i <- 0..50 {{ names.push(f"n{{i}}"); }}
        c.served += 1;
        yield doc.get("id").unwrap_or(doc.&).as_i64().unwrap_or(-1) + names.len() as i64;
    }};
}}

fun main() -> i32 {{
    var conn = Conn.{{ pool: make_pool(), served: 0 }};
    var total: i64 = 0;
    for _ <- 0..{0} {{
        total += serve(conn.&mut, "{{\"id\": 7, \"tags\": [\"a\", \"b\", \"c\"]}}");
    }}
    // The pool leaves this function with the connection.
    const moved = move conn;
    if total != {0} * 57 or moved.served != {0} {{ return 1; }}
    return 0;
}}
)SL", rounds);
        DriverOptions opts;
        opts.command = slang::driver::Command::Build;
        opts.allow_unused = true; // Not what this test is about.
        opts.profile_region = true;
        opts.std_path = std_dir.string();
        opts.output_path = (tmp / "program").string();
        opts.input_files = {(tmp / "main.sl").string()};
        Driver driver(opts);
        std::istringstream in;
        std::ostringstream out;
        std::ostringstream err;
        REQUIRE(driver.run(in, out, err) == 0);
        const fs::path prof = tmp / "prof.json";
        const std::string cmd = "SLANG_PROFILE_OUT=\"" + prof.string() +
                                "\" \"" + (tmp / "program").string() + "\"";
        const int rc = std::system(cmd.c_str());
        CHECK(WIFEXITED(rc));
        CHECK(WEXITSTATUS(rc) == 0);
        std::ifstream ifs(prof);
        const std::string json((std::istreambuf_iterator<char>(ifs)),
                               std::istreambuf_iterator<char>());
        const auto at = json.find("\"region_slabs\": ");
        REQUIRE(at != std::string::npos);
        return std::stol(json.substr(at + 16));
    };
    const long few = slabs_for(3);
    CHECK(few > 0);
    CHECK(slabs_for(500) == few);
}
