/// @file
/// @brief std.json, run through the driver.

#include <catch2/catch_test_macros.hpp>

#include "std_program.hpp"

TEST_CASE("std.json accepts and rejects the RFC 8259 grammar",
          "[driver][std][e2e][json]")
{
    CHECK(run_std_program("slang_std_json_parse_test", R"SL(import std.core;
import std.collections;
import std.io;
import std.json;

/// Hands out one byte per read, so every token crosses a buffer boundary.
struct Trickle {
    data: []u8;
    pos: usize;
    pub fun read(self: *mut Self, buf: []mut u8) -> core.Result![usize, io.IoError] {
        if self.pos == self.data.len() or buf.len() == 0 { return core.Result.Ok(0); }
        buf[0] = self.data[self.pos];
        self.pos += 1;
        return core.Result.Ok(1);
    }
}

fun kind_code(k: *json.JsonErrorKind) -> i64 {
    return match k.* {
        json.JsonErrorKind.UnexpectedChar => 1,
        json.JsonErrorKind.UnexpectedEof => 2,
        json.JsonErrorKind.InvalidLiteral => 3,
        json.JsonErrorKind.InvalidNumber => 4,
        json.JsonErrorKind.NumberOutOfRange => 5,
        json.JsonErrorKind.ControlChar => 6,
        json.JsonErrorKind.InvalidEscape => 7,
        json.JsonErrorKind.InvalidUtf8 => 8,
        json.JsonErrorKind.TooDeep => 9,
        json.JsonErrorKind.TrailingData => 10,
        json.JsonErrorKind.Io(_) => 12,
    };
}

fun encoded(r: core.Result![json.JsonValue, json.JsonError]) -> String {
    return match move r {
        core.Result.Ok(doc) => json.encode(doc.&).unwrap_or(String("encode failed")),
        core.Result.Err(_) => String("parse failed"),
    };
}

/// Parses `src` both ways and compares the compact output.
fun accepts(src: str, want: str) -> bool {
    return :r region {
        var slow = Trickle.{ data: src.as_bytes(), pos: 0 };
        const a = encoded(json.parse(src));
        const b = encoded(json.parse_reader(slow.&mut));
        const ok = a == want and b == want;
        if not ok { println(f"accept {src}: got {a} and {b}"); }
        yield :r ok;
    };
}

fun rejects(src: str, want: i64, at: usize) -> bool {
    return :r region {
        match json.parse(src) {
            core.Result.Ok(_) => { println(f"accepted {src}"); yield :r false; }
            core.Result.Err(e) => {
                const code = kind_code(e.kind.&);
                if code != want or e.pos != at { println(f"reject {src}: kind {code} at {e.pos}"); yield :r false; }
                yield :r true;
            }
        }
    };
}

@[unsafe]
fun raw_string(bytes: []u8) -> i64 {
    return :r region {
        match json.parse(str_from_raw(slice_ptr(bytes), bytes.len())) {
            core.Result.Ok(_) => { yield :r 0; }
            core.Result.Err(e) => { yield :r kind_code(e.kind.&); }
        }
    };
}

fun nested(depth: usize) -> i64 {
    var text = collections.ByteBuf(cap: 1024);
    for var i: usize = 0; i < depth; i += 1 { text.push_byte(91); }
    for var i: usize = 0; i < depth; i += 1 { text.push_byte(93); }
    return raw_string(text.as_bytes());
}

fun main() -> i64 {
    var ok = true;
    // Values and whitespace.
    ok = accepts("null", "null") and ok;
    ok = accepts(" \t\r\n true \n", "true") and ok;
    ok = accepts("false", "false") and ok;
    ok = accepts("[]", "[]") and ok;
    ok = accepts("{ }", "{}") and ok;
    ok = accepts("[ 1 , [ ] , { } ]", "[1,[],{}]") and ok;
    ok = accepts("{\"a\":{\"b\":[{}]}}", "{\"a\":{\"b\":[{}]}}") and ok;
    ok = accepts("{\"a\":1,\"a\":2}", "{\"a\":2}") and ok;
    ok = accepts("{\"\":0}", "{\"\":0}") and ok;
    // Numbers.
    ok = accepts("0", "0") and ok;
    ok = accepts("-0", "0") and ok;
    ok = accepts("-0.0", "-0.0") and ok;
    ok = accepts("1.5", "1.5") and ok;
    ok = accepts("1E3", "1000.0") and ok;
    ok = accepts("25e-1", "2.5") and ok;
    ok = accepts("0.1", "0.1") and ok;
    ok = accepts("1e-400", "0.0") and ok;
    ok = accepts("1.7976931348623157e308", "1.7976931348623157e+308") and ok;
    ok = accepts("9223372036854775807", "9223372036854775807") and ok;
    ok = accepts("-9223372036854775808", "-9223372036854775808") and ok;
    ok = accepts("9223372036854775808", "9223372036854775808") and ok;
    ok = accepts("-9223372036854775809", "-9223372036854775809") and ok;
    ok = accepts("[123456789012345678901234567890]", "[123456789012345678901234567890]") and ok;
    // Strings.
    ok = accepts("\"\"", "\"\"") and ok;
    ok = accepts("\"\\\"\\\\\\/\\b\\f\\n\\r\\t\"", "\"\\\"\\\\/\\b\\f\\n\\r\\t\"") and ok;
    ok = accepts("\"\\u0041\\u00E9\\u20ac\\ud83d\\ude00\"", "\"Aé€😀\"") and ok;
    ok = accepts("\"\\u0000\\u001f\"", "\"\\u0000\\u001f\"") and ok;
    ok = accepts("\"é€😀\"", "\"é€😀\"") and ok;

    ok = rejects("", 2, 0) and ok;
    ok = rejects("  ", 2, 2) and ok;
    ok = rejects("[", 2, 1) and ok;
    ok = rejects("[1", 2, 2) and ok;
    ok = rejects("[1,", 2, 3) and ok;
    ok = rejects("[1,]", 1, 3) and ok;
    ok = rejects("[,1]", 1, 1) and ok;
    ok = rejects("[1 2]", 1, 3) and ok;
    ok = rejects("[1}", 1, 2) and ok;
    ok = rejects("]", 1, 0) and ok;
    ok = rejects("{\"a\"}", 1, 4) and ok;
    ok = rejects("{\"a\":}", 1, 5) and ok;
    ok = rejects("{\"a\":1,}", 1, 7) and ok;
    ok = rejects("{\"a\":1]", 1, 6) and ok;
    ok = rejects("{a:1}", 1, 1) and ok;
    ok = rejects("{1:1}", 1, 1) and ok;
    ok = rejects("1 2", 10, 2) and ok;
    ok = rejects("nulll", 10, 4) and ok;
    ok = rejects("[] []", 10, 3) and ok;
    ok = rejects("nul", 3, 3) and ok;
    ok = rejects("trux", 3, 3) and ok;
    ok = rejects("NaN", 1, 0) and ok;
    ok = rejects("01", 4, 2) and ok;
    ok = rejects("-01", 4, 3) and ok;
    ok = rejects("-", 4, 1) and ok;
    ok = rejects("1.", 4, 2) and ok;
    ok = rejects(".5", 1, 0) and ok;
    ok = rejects("+1", 1, 0) and ok;
    ok = rejects("1e", 4, 2) and ok;
    ok = rejects("1e+", 4, 3) and ok;
    ok = rejects("1e400", 5, 5) and ok;
    ok = rejects("-1e400", 5, 6) and ok;
    ok = rejects("\"abc", 2, 4) and ok;
    ok = rejects("\"a\nb\"", 6, 3) and ok;
    ok = rejects("\"\\x\"", 7, 3) and ok;
    ok = rejects("\"\\u12g4\"", 7, 6) and ok;
    ok = rejects("\"\\ud800\"", 7, 8) and ok;
    ok = rejects("\"\\udc00\"", 7, 7) and ok;
    ok = rejects("\"\\ud800\\u0041\"", 7, 13) and ok;
    if not ok { return 1; }

    // Malformed UTF-8: stray tail, overlong, surrogate, too large, cut short.
    const stray: [3]u8 = [34, 128, 34];
    const overlong: [4]u8 = [34, 192, 128, 34];
    const surrogate: [5]u8 = [34, 237, 160, 128, 34];
    const large: [6]u8 = [34, 244, 144, 128, 128, 34];
    const cut: [4]u8 = [34, 226, 130, 34];
    if raw_string(stray[..]) != 8 or raw_string(overlong[..]) != 8 or raw_string(surrogate[..]) != 8 { return 2; }
    if raw_string(large[..]) != 8 or raw_string(cut[..]) != 8 { return 3; }

    if nested(512) != 0 or nested(513) != 9 { return 4; }

    // Without a region the document owns its memory on the heap.
    const src = "{\"a\":[\"x\",{\"b\":\"y\"}],\"a2\":\"z\",\"a2\":\"w\"}";
    const doc = encoded(json.parse(src));
    if doc.len() != 30 { return 5; }
    match json.parse(src) {
        core.Result.Ok(d) => { if d.get("a2").is_none() or d.get("nope").is_some() { return 6; } }
        core.Result.Err(_) => { return 7; }
    }
    return 0;
}
)SL") == 0);
}

TEST_CASE("std.json writes every derivable type and refuses invalid documents",
          "[driver][std][e2e][json]")
{
    CHECK(run_std_program("slang_std_json_write_test", R"SL(import std.core;
import std.collections;
import std.io;
import std.json;

struct Point { x: i64; y: f32; }
struct Temp {
    deg: i64;
    pub fun to_json![W: io.Writer](self: *Self, w: *mut json.JsonWriter![W]) -> core.Result![(), io.IoError] {
        return w.write(f"{self.deg}C");
    }
}
struct Node { name: str; kids: collections.Vec![Node]; }
struct All {
    s: str; b: bool; i: i8; u: u64; big: bigint; p: Point; t: Temp;
    some: core.Option![i64]; none: core.Option![i64];
    v: collections.Vec![Point]; m: collections.HashMap![str, i64];
    a: [2]i64; tup: (i64, str); unit: (); un: Union![i64, str];
}

/// Accepts two bytes per write and fails after `room` bytes.
struct Full {
    room: usize;
    pub fun write(self: *mut Self, buf: []u8) -> core.Result![usize, io.IoError] {
        if self.room == 0 { return core.Result.Err(io.IoError.BrokenPipe); }
        self.room -= 1;
        return core.Result.Ok(if buf.len() > 1 { yield 2; } else { yield buf.len(); });
    }
    pub fun flush(self: *mut Self) -> core.Result![(), io.IoError] { return core.Result.Ok(()); }
}

fun same(got: str, want: str) -> bool {
    if got != want { println(f"got  {got}"); println(f"want {want}"); }
    return got == want;
}

fun encoded(got: String, want: str) -> bool { return same(got as str, want); }

fun enc![T](val: T) -> String { return json.encode(move val).unwrap_or(String("failed")); }

fun broken(r: core.Result![(), io.IoError]) -> bool {
    return match r {
        core.Result.Err(e) => match e { io.IoError.BrokenPipe => true, _ => false, },
        core.Result.Ok(_) => false,
    };
}

fun nan() -> f64 { const z: f64 = 0.0; return z / z; }

fun main() -> i64 {
    var ok = true;
    region {
        ok = encoded(enc(-9223372036854775807 - 1), "-9223372036854775808") and ok;
        ok = encoded(enc("q\"\\\n\u{1}"), "\"q\\\"\\\\\\n\\u0001\"") and ok;
        ok = encoded(enc((1, "two", 3.0, ())), "[1,\"two\",3.0,null]") and ok;
        ok = encoded(enc(.{ id: 7, ok: true }), "{\"id\":7,\"ok\":true}") and ok;

        var v = collections.Vec![Point]();
        v.push(Point.{ x: 1, y: 0.5 });
        v.push(Point.{ x: 2, y: -2.0 });
        var m = collections.HashMap![str, i64](cap: 4);
        _ = m.insert("k", 9);
        const all = All.{
            s: "hi", b: false, i: -5, u: 18446744073709551615, big: 123456789012345678901234567890,
            p: Point.{ x: 3, y: 1.0 }, t: Temp.{ deg: 21 },
            some: core.Option![i64].Some(4), none: core.Option![i64].None,
            v: move v, m: move m, a: [5, 6], tup: (1, "z"), unit: (), un: "u",
        };
        ok = encoded(enc(all.&), "{\"s\":\"hi\",\"b\":false,\"i\":-5,\"u\":18446744073709551615,\"big\":123456789012345678901234567890,\"p\":{\"x\":3,\"y\":1.0},\"t\":\"21C\",\"some\":4,\"none\":null,\"v\":[{\"x\":1,\"y\":0.5},{\"x\":2,\"y\":-2.0}],\"m\":{\"k\":9},\"a\":[5,6],\"tup\":[1,\"z\"],\"unit\":null,\"un\":\"u\"}") and ok;

        var root = Node.{ name: "r", kids: collections.Vec![Node]() };
        root.kids.push(Node.{ name: "c", kids: collections.Vec![Node]() });
        ok = encoded(enc(root.&), "{\"name\":\"r\",\"kids\":[{\"name\":\"c\",\"kids\":[]}]}") and ok;
        ok = encoded(json.encode_pretty(root.&).unwrap_or(String("failed")), "{\n  \"name\": \"r\",\n  \"kids\": [\n    {\n      \"name\": \"c\",\n      \"kids\": []\n    }\n  ]\n}") and ok;

        if json.encode(nan()).is_ok() or json.encode((1.0, nan())).is_ok() { ok = false; }
    }
    if not ok { return 1; }
    // Encoding needs no region.
    if json.encode(1).is_err() { return 2; }

    // Calls that cannot lead to valid JSON fail.
    var out = io.MemWriter();
    var w = json.JsonWriter(out.&mut);
    if w.end_object().is_ok() or w.key("a").is_ok() { return 3; }
    _ = w.begin_object();
    if w.write_i64(1).is_ok() or w.end_array().is_ok() { return 4; }
    _ = w.key("a");
    if w.key("b").is_ok() or w.end_object().is_ok() { return 5; }
    _ = w.begin_array();
    _ = w.write_null();
    if w.key("c").is_ok() or w.end_object().is_ok() { return 6; }
    _ = w.end_array();
    _ = w.end_object();
    if w.write_null().is_ok() { return 7; }
    if not same(out.as_str(), "{\"a\":[null]}") { return 8; }

    // Nesting in the writer is unlimited.
    var deep = io.MemWriter();
    var dw = json.JsonWriter(deep.&mut);
    for var i = 0; i < 300; i += 1 { _ = dw.begin_array(); _ = dw.write_i64(i); }
    for var i = 0; i < 300; i += 1 { if dw.end_array().is_err() { return 9; } }
    if deep.as_str().len() != 600 + 299 + 10 + 180 + 600 { return 10; }

    // Short writes are continued and errors come back to the caller.
    var full = Full.{ room: 3 };
    if not broken(json.encode_writer(full.&mut, "abcdefgh")) { return 11; }
    var enough = Full.{ room: 6 };
    if json.encode_writer(enough.&mut, "abcdefgh").is_err() { return 12; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("std.json streams files in both directions",
          "[driver][std][e2e][json]")
{
    CHECK(run_std_program("slang_std_json_stream_test", R"SL(import std.core;
import std.collections;
import std.fs;
import std.io;
import std.json;

struct Row { id: i64; name: str; tags: []str; }

fun write_rows(path: str, n: i64) -> core.Result![(), io.IoError] {
    var file = fs.File.create(path)?;
    var buf = io.BufWriter(file.&mut);
    var w = json.JsonWriter(buf.&mut);
    const tags = ["x", "long \"tag\""];
    w.begin_array()?;
    for var i = 0; i < n; i += 1 {
        w.write(Row.{ id: i, name: "row", tags: tags[..] })?;
    }
    w.end_array()?;
    return w.flush();
}

/// Sums the ids without building a document.
fun sum_ids(path: str) -> core.Result![i64, json.JsonError] {
    var file = match fs.File.open(path) { core.Result.Ok(f) => f, core.Result.Err(_) => { return core.Result.Ok(-1); } };
    var r = json.JsonReader(file.&mut, max_depth: 2);
    var sum = 0;
    var next_is_id = false;
    for {
        match r.next_token()? {
            json.JsonToken.Key(k) => { next_is_id = k == "id"; }
            json.JsonToken.Int(n) => { if next_is_id { sum += n; } }
            json.JsonToken.Eof => { break; }
            _ => {}
        }
    }
    return core.Result.Ok(sum);
}

fun main() -> i64 {
    const path = "rows.json";
    if write_rows(path, 3000).is_err() { return 1; }
    // Arrays inside rows make this three levels deep.
    if sum_ids(path).is_ok() { return 2; }
    const total = :r region {
        var file = match fs.File.open(path) { core.Result.Ok(f) => f, core.Result.Err(_) => { yield :r -3; } };
        match json.parse_reader(file.&mut) {
            core.Result.Err(_) => { yield :r -1; }
            core.Result.Ok(doc) => {
                var sum = 0;
                for var i: usize = 0; doc.at(i).is_some(); i += 1 {
                    const row = doc.at(i).unwrap_or(doc.&);
                    const tag = row.get("tags").unwrap_or(row).at(1).unwrap_or(row).as_str().unwrap_or("");
                    if tag != "long \"tag\"" { yield :r -2; }
                    sum += row.get("id").unwrap_or(row).as_i64().unwrap_or(-1);
                }
                yield :r sum;
            }
        }
    };
    _ = fs.remove(path);
    if total != 2999 * 1500 { return 3; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("Enums are written as JSON with their variant and value",
          "[driver][std][e2e][json]")
{
    CHECK(run_std_program("slang_enum_json_test", R"SL(import std.core;
import std.collections;
import std.io;
import std.json;

enum Shape {
    Dot,
    Circle(f64),
    Rect(i64, i64),
    Group(str, collections.Vec![Shape]),
}

enum Tagged![T] { One(T), Nothing }

fun written![T](val: T, want: str) -> bool {
    var out = io.MemWriter();
    match json.encode_writer(out.&mut, move val) {
        core.Result.Ok(_) => { return out.as_str() == want; }
        core.Result.Err(_) => { return false; }
    }
}

fun main() -> i32 {
    if not written(Shape.Dot, "{\"type\":\"Dot\"}") { return 1; }
    if not written(Shape.Circle(2.5), "{\"type\":\"Circle\",\"value\":2.5}") { return 2; }
    if not written(Shape.Rect(3, 4), "{\"type\":\"Rect\",\"value\":[3,4]}") { return 3; }
    var members = collections.Vec![Shape]();
    members.push(Shape.Dot);
    const group = Shape.Group("g", move members);
    const want = "{\"type\":\"Group\",\"value\":[\"g\",[{\"type\":\"Dot\"}]]}";
    if not written(group.&, want) or not written(group.&, want) { return 4; }
    if not written(Tagged![i64].One(7), "{\"type\":\"One\",\"value\":7}") { return 5; }
    if not written(Tagged![str].Nothing, "{\"type\":\"Nothing\"}") { return 6; }
    return 0;
}
)SL") == 0);
}
