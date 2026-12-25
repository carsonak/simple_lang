/// @file
/// @brief The standard library, run through the driver.

#include "../support/temp_dir.hpp"
#include "std_program.hpp"

#include "slang/diag/diagnostic.hpp"
#include "slang/driver/driver.hpp"
#include "slang/lexer/lexer.hpp"
#include "slang/source/source_buffer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using namespace slang::driver;
using namespace slang::support;

TEST_CASE("Pure-simple_lang std.{core,collections,io,env,sync} work E2E",
          "[driver][std][e2e][timing]") {
  namespace fs = std::filesystem;
  const fs::path std_dir = SLANG_SOURCE_STD_DIR;

  const fs::path tmp = slang::test_support::unique_temp_dir("slang_std_phase3_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp, ec);

  const fs::path main_sl = tmp / "main.sl";
  {
    std::ofstream f(main_sl);
    f << "import std.core;\n"
      << "import std.collections;\n"
      << "import std.io;\n"
      << "import std.env;\n"
      << "import std.sync;\n\n"
      << "fun main() -> i64 {\n"
      << "    var v = collections.Vec![i64](cap: 4);\n"
      << "    v.push(30);\n"
      << "    v.push(10);\n"
      << "    v.push(20);\n"
      << "    collections.sort_by(v[..], core.compare![i64]);\n"
      << "    const v0 = match v.get(0) {\n"
      << "        core.Option.Some(x) => x.*,\n"
      << "        core.Option.None => 0,\n"
      << "    };\n\n"
      << "    var hm = collections.HashMap![str, i64](cap: 8);\n"
      << "    _ = hm.insert(\"alpha\", 7);\n"
      << "    _ = hm.insert(\"beta\", 13);\n"
      << "    const hv = match hm.get(\"alpha\") {\n"
      << "        core.Option.Some(x) => x.*,\n"
      << "        core.Option.None => 0,\n"
      << "    };\n\n"
      << "    var dq = collections.Deque![i64](cap: 4);\n"
      << "    dq.push_back(5);\n"
      << "    dq.push_front(2);\n"
      << "    const dq_f = match dq.pop_front() {\n"
      << "        core.Option.Some(x) => x,\n"
      << "        core.Option.None => 0,\n"
      << "    };\n\n"
      << "    var hp = collections.BinaryHeap![i64](cap: 4);\n"
      << "    hp.push(3);\n"
      << "    hp.push(9);\n"
      << "    hp.push(1);\n"
      << "    const hp_top = match hp.pop() {\n"
      << "        core.Option.Some(x) => x,\n"
      << "        core.Option.None => 0,\n"
      << "    };\n\n"
      << "    var sb = String();\n"
      << "    sb.push_str(\"ok\");\n\n"
      << "    var cur = io.Cursor(sb as []u8);\n"
      << "    const has_cwd = env.cwd().is_ok();\n\n"
      << "    var mu = sync.Mutex![i64](40);\n"
      << "    {\n"
      << "        var g = mu.lock();\n"
      << "        g.* = g.* + 2;\n"
      << "    }\n"
      << "    const mu_v = mu.lock().*;\n\n"
      << "    var at = sync.Atomic(initial: 5);\n"
      << "    _ = at.fetch_add(3);\n\n"
      << "    const cwd_bonus: i64 = if has_cwd { yield 1; } else { yield 0; };\n"
      << "    return v0 + hv + dq_f + hp_top + (cur.position() as i64) + (sb.len() as i64) + mu_v "
         "+ at.load() + cwd_bonus;\n"
      << "}\n";
  }

  const fs::path exe_out = tmp / "std_test_bin";
  DriverOptions opts;
  opts.command = slang::driver::Command::Build;
  opts.allow_unused = true; // Not what this test is about.
  opts.std_path = std_dir.string();
  opts.output_path = exe_out.string();
  opts.input_files = {main_sl.string()};
  Driver driver(opts);
  std::istringstream in;
  std::ostringstream out;
  std::ostringstream err;
  CHECK(driver.run(in, out, err) == 0);
  CHECK(err.str() == "");
  REQUIRE(fs::exists(exe_out));

  const int rc = std::system(exe_out.string().c_str());
  CHECK(WIFEXITED(rc));
  // v0(10) + hv(7) + dq_f(2) + hp_top(9) + cur_pos(0) + sb_len(2) + mu_v(42) + at(8) + cwd(1) = 81
  CHECK(WEXITSTATUS(rc) == 81);

  fs::remove_all(tmp, ec);
}

TEST_CASE("std containers, Rc, and Mutex own and destroy their elements",
          "[driver][std][e2e][ownership][timing]") {
  // Destructors append their id as a digit to `log`; a non-zero result names the first failed
  // check. Every D shares `log`, so it is a Cell.
  CHECK(run_std_program("slang_std_ownership_test", R"SL(import std.core;
import std.collections;
import std.sync;

struct D {
    id: i64;
    log: *core.Cell![i64];
    fun drop(self: *mut Self) { self.log.set(self.log.get() * 10 + self.id); }
}
fun mk(id: i64, log: *core.Cell![i64]) -> D { return D.{ id: id, log: log }; }
fun by_id(a: *D, b: *D) -> core.Ordering { return core.compare![i64](a.id.&, b.id.&); }

fun main() -> i64 {
    const log = core.Cell(0);
    const l = log.&;
    {
        var v = collections.Vec![D]();
        for var i: i64 = 3; i > 0; i -= 1 { v.push(mk(i, l)); }
        collections.sort_by(v[..], by_id);
        if log.get() != 0 { return 1; }
        v[1] = mk(7, l);
        if log.get() != 2 { return 2; }
        match v.pop() { core.Option.Some(d) => { if d.id != 3 { return 3; } } core.Option.None => {} }
        if log.get() != 23 { return 4; }
        match v.get(0) { core.Option.Some(p) => { if p.id != 1 { return 5; } } core.Option.None => { return 6; } }
    }
    if log.get() != 2371 { return 7; }

    log.set(0);
    {
        var m = collections.HashMap![str, D]();
        for var i: i64 = 0; i < 2; i += 1 { _ = m.insert("a", mk(i + 1, l)); }
        _ = m.insert("b", mk(3, l));
        if log.get() != 1 { return 8; }
        match m.remove("b") { core.Option.Some(d) => { if d.id != 3 { return 9; } } core.Option.None => { return 10; } }
        if m.contains("b") or log.get() != 13 { return 11; }
    }
    if log.get() != 132 { return 12; }

    var h = collections.HashMap![i64, i64]();
    for var i: i64 = 0; i < 2000; i += 1 { _ = h.insert(i, i * 2); _ = h.remove(i - 3); }
    if h.len() != 3 or h.cap() > 64 { return 13; }

    log.set(0);
    {
        var q = collections.Deque![D](cap: 2);
        q.push_back(mk(1, l)); q.push_back(mk(2, l)); q.push_front(mk(3, l));
        _ = q.pop_front();
        if log.get() != 3 { return 14; }
        const r = core.Rc![D](mk(5, l));
        const r2 = r.dup();
        if r2.id != 5 { return 15; }
        var mu = sync.Mutex![D](mk(6, l));
        mu.lock().* = mk(8, l);
        if log.get() != 36 { return 16; }
    }
    if log.get() != 368521 { return 17; }

    var big = collections.BinaryHeap![bigint]();
    big.push(5); big.push(9); big.push(7);
    var s: bigint = 0;
    for { match big.pop() { core.Option.Some(x) => { s = s * 10 + x; } core.Option.None => { break; } } }
    if s != 975 { return 18; }
    var nums = collections.Vec![i64]();
    nums.push(2); nums.push(1);
    collections.sort(nums[..]);
    match nums.get(0) { core.Option.Some(x) => { if x.* != 1 { return 19; } } core.Option.None => { return 20; } }
    return 0;
}
)SL") == 0);
}

TEST_CASE("std.fs reads, writes, and replaces files without leaving debris",
          "[driver][std][e2e][fs]") {
  // A non-zero result names the first failed check; 99 is an I/O error.
  CHECK(run_std_program("slang_std_fs_test", R"SL(import std.core;
import std.collections;
import std.io;
import std.fs;

type Edited = core.Result![collections.Vec![u8], io.IoError];

fun double_it(old: []u8) -> Edited {
    var v = collections.Vec![u8]();
    for var i: usize = 0; i < old.len() * 2; i += 1 { v.push(old[i % old.len()]); }
    return Edited.Ok(v);
}
fun refuse(old: []u8) -> Edited { return Edited.Err(io.IoError.InvalidInput); }
fun start(old: []u8) -> Edited {
    var v = collections.Vec![u8]();
    if old.len() == 0 { v.push(33); }
    return Edited.Ok(v);
}

type Res = core.Result![i64, io.IoError];

fun is(path: str, want: str) -> bool {
    return match fs.read_all(path) { core.Result.Ok(b) => b.as_str() == want, core.Result.Err(_) => false, };
}

@[unsafe]
fun run() -> core.Result![i64, io.IoError] {
    fs.create_dir("sub")?;
    const a = "sub/a.txt";
    fs.write_all(a, "hello" as []u8)?;
    fs.append_all(a, " world" as []u8)?;
    if not is(a, "hello world") { return Res.Ok(1); }

    fs.set_permissions(a, fs.Permissions(0o600))?;
    const md = fs.metadata(a)?;
    if md.size != 11 or md.mode != 0o600 or not md.is_file or md.is_dir or md.mtime_ns <= 0 { return Res.Ok(2); }
    if not fs.metadata("sub")?.is_dir { return Res.Ok(3); }

    fs.edit_atomic(a, double_it)?;
    if not is(a, "hello worldhello world") or fs.metadata(a)?.mode != 0o600 { return Res.Ok(4); }
    match fs.edit_atomic(a, refuse) { core.Result.Ok(_) => { return Res.Ok(5); } core.Result.Err(_) => {} }
    if not is(a, "hello worldhello world") { return Res.Ok(6); }
    fs.edit_atomic("sub/new", start)?;
    if not is("sub/new", "!") { return Res.Ok(7); }
    fs.remove("sub/new")?;
    // The rename over a directory fails after the replacement was written.
    fs.create_dir("sub/d")?;
    match fs.edit_atomic("sub/d", start) { core.Result.Ok(_) => { return Res.Ok(8); } core.Result.Err(_) => {} }
    fs.remove_dir("sub/d")?;

    const b = "sub/b.txt";
    fs.rename(a, b)?;
    {
        var f = fs.File.open_rw(b)?;
        f.truncate(5)?;
        if f.pwrite(1, "AB" as []u8)? != 2 { return Res.Ok(9); }
        if f.seek(io.SeekFrom.End(-2))? != 3 { return Res.Ok(10); }
        var rest = collections.ByteBuf();
        if f.read_to_end(rest.&mut)? != 2 or rest.as_str() != "lo" { return Res.Ok(11); }
        f.sync()?;
        f.close()?;
        f.close()?;
    }
    if not is(b, "hABlo") { return Res.Ok(12); }
    const again = match fs.File.open_with(b, fs.OpenOptions.create().exclusive()) {
        core.Result.Err(e) => match e { io.IoError.AlreadyExists => true, _ => false, },
        core.Result.Ok(_) => false,
    };
    if not again { return Res.Ok(13); }
    const gone = match fs.File.open(a) {
        core.Result.Err(e) => match e { io.IoError.NotFound => true, _ => false, },
        core.Result.Ok(_) => false,
    };
    if not gone { return Res.Ok(14); }
    fs.remove(b)?;
    // Fails unless every temporary file is gone as well.
    fs.remove_dir("sub")?;
    return Res.Ok(0);
}

fun main() -> i64 {
    return match run() { core.Result.Ok(n) => n, core.Result.Err(_) => 99, };
}
)SL") == 0);
}

TEST_CASE("Buffered readers and writers wrap any reader or writer", "[driver][std][e2e][io]") {
  CHECK(run_std_program("slang_std_buffered_io_test", R"SL(import std.core;
import std.collections;
import std.fs;
import std.io;

/// Hands out one byte per read.
struct Trickle {
    src: io.Cursor;
    pub fun read(self: *mut Self, buf: []mut u8) -> core.Result![usize, io.IoError] { return self.src.read(buf[0..1]); }
}
/// Accepts two bytes per write and fails once `left` runs out.
struct Choppy {
    out: *mut collections.ByteBuf;
    left: *core.Cell![i64];
    pub fun write(self: *mut Self, src: []u8) -> core.Result![usize, io.IoError] {
        if self.left.get() == 0 { return core.Result.Err(io.IoError.BrokenPipe); }
        self.left.set(self.left.get() - 1);
        const n: usize = if src.len() < 2 { yield src.len(); } else { yield 2; };
        self.out.push_bytes(src[0..n]);
        return core.Result.Ok(n);
    }
    pub fun flush(self: *mut Self) -> core.Result![(), io.IoError] { return core.Result.Ok(()); }
}

fun run() -> core.Result![i64, io.IoError] {
    var r = io.BufReader(Trickle.{ src: io.Cursor("one\r\ntwo\n\nlast" as []u8) }, cap: 3);
    var line = String();
    var lines: i64 = 0;
    for r.read_line(line.&mut)? { lines += 1; line.push_str("|"); }
    if lines != 4 or line[..] != "one|two||last|" { return core.Result.Ok(1); }

    var cur = io.Cursor("abcdef" as []u8);
    var br = io.BufReader(cur.&mut, cap: 4);
    var got: [5]u8;
    br.read_exact(got[..])?;
    if got[0] != 97 or got[4] != 101 or br.peek_byte()? != 102 or br.read_byte()? != 102 or br.read_byte()? != -1 { return core.Result.Ok(2); }
    match br.read_exact(got[0..1]) { core.Result.Ok(_) => { return core.Result.Ok(3); } core.Result.Err(_) => {} }

    var sink = collections.ByteBuf();
    const left = core.Cell(100);
    {
        var w = io.BufWriter(Choppy.{ out: sink.&mut, left: left.& }, cap: 8);
        w.write_str("hello ")?; w.write_str("wide world, ")?; w.write_str("bye")?;
    }
    if sink.as_str() != "hello wide world, bye" { return core.Result.Ok(4); }
    sink.clear();
    left.set(2);
    {
        var w = io.BufWriter(Choppy.{ out: sink.&mut, left: left.& }, cap: 8);
        w.write_str("abcdef")?;
        match w.flush() { core.Result.Ok(_) => { return core.Result.Ok(5); } core.Result.Err(_) => {} }
        left.set(9);
        w.flush()?;
    }
    if sink.as_str() != "abcdef" { return core.Result.Ok(6); }

    {
        var f = fs.File.create("buf.txt")?;
        {
            var w = io.BufWriter(f.&mut);
            w.write_str("via pointer")?;
            w.flush()?;
        }
        _ = f.seek(io.SeekFrom.Start(0))?;
        var back = io.BufReader(move f);
        line.clear();
        _ = back.read_line(line.&mut)?;
        if line[..] != "via pointer" { return core.Result.Ok(7); }
    }
    return core.Result.Ok(0);
}
fun main() -> i64 { return match run() { core.Result.Ok(n) => n, core.Result.Err(_) => 99, }; }
)SL") == 0);
}

TEST_CASE("Enum methods and the Option and Result helpers move their payloads",
          "[driver][std][e2e][enum]") {
  CHECK(run_std_program("slang_std_enum_methods_test", R"SL(import std.core;
import std.collections;

struct D { id: i64; log: *core.Cell![i64]; fun drop(self: *mut Self) { self.log.set(self.log.get() * 10 + self.id); } }

enum Shape {
    Dot,
    Box(i64, i64),

    pub fun area(self: *Self) -> i64 { return match self.* { Shape.Box(w, h) => w * h, Shape.Dot => 0, }; }
    fun unit() -> Self { return Shape.Box(1, 1); }
}

fun opt(x: i64) -> core.Option![i64] { return if x > 0 { yield core.Option![i64].Some(x); } else { yield core.Option![i64].None; }; }
fun res(x: i64) -> core.Result![i64, str] { if x > 0 { return core.Result.Ok(x); } return core.Result.Err("neg"); }

fun main() -> i64 {
    const b = Shape.Box(6, 7);
    if b.area() != 42 or Shape.Dot.area() != 0 or Shape.unit().area() != 1 { return 1; }
    if opt(3).unwrap_or(9) != 3 or opt(-3).unwrap_or(9) != 9 { return 2; }
    if opt(3).map(fun(x: i64) -> str { return "yes"; }).unwrap_or("no") != "yes" { return 3; }
    if opt(3).and_then(fun(x: i64) -> core.Option![i64] { return opt(x - 5); }).is_some() { return 4; }
    if opt(-1).ok_or("none").is_ok() or res(4).ok().unwrap_or(0) != 4 or res(-4).ok().is_some() { return 5; }
    if res(-4).map_err(fun(e: str) -> i64 { return e.len() as i64; }).is_ok() { return 6; }

    const log = core.Cell(0);
    const l = log.&;
    {
        var v = collections.Vec![D]();
        v.push(D.{ id: 1, log: l });
        const kept = v.pop().unwrap_or(D.{ id: 2, log: l });
        if l.get() != 2 or kept.id != 1 { return 7; }
        const other = v.pop().unwrap_or(D.{ id: 3, log: l });
        if l.get() != 2 or other.id != 3 { return 8; }
        const some = core.Option![D].Some(D.{ id: 4, log: l });
        const r = (move some).ok_or(5);
        if r.is_err() { return 9; }
    }
    if l.get() != 2431 { return 10; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("std hands out owned Strings and keys maps by them", "[driver][std][e2e][string]") {
  CHECK(run_std_program("slang_std_string_test", R"SL(import std.core;
import std.collections;
import std.env;
import std.fs;
import std.io;
import std.json;

@[unsafe]
fun main() -> i32 {
    var table = collections.HashMap![String, i64]();
    for i <- 0..40 { _ = table.insert(f"key{i}", i); }
    _ = table.insert(String("key7"), 70);
    if table.len() != 40 { return 1; }
    const seven = match table.get("key7") { core.Option.Some(p) => p.*, core.Option.None => -1, };
    if seven != 70 { return 2; }
    _ = table.remove("key3");
    if table.contains("key3") { return 3; }
    const map_json = match json.encode(table.&) { core.Result.Ok(s) => move s, core.Result.Err(_) => String("x"), };
    if map_json.len() < 100 { return 12; }

    var names = collections.Vec![String]();
    names.push(String("b")); names.push(String("a")); names.push(String("c"));
    collections.sort(names[..]);
    const first = names.pop().unwrap_or(String());
    if first != "c" { return 13; }

    if env.get("SLANG_DOES_NOT_EXIST").is_some() { return 4; }
    if env.get("PATH").is_none() { return 5; }
    const here = env.cwd().unwrap_or(String());
    if here.len() == 0 { return 6; }

    const good = "h\u{e9}\n";
    const bad: [3]u8 = [104, 255, 10];
    if fs.write_all("probe.txt", good as []u8).is_err() { return 7; }
    const text = fs.read_text("probe.txt").unwrap_or(String());
    if text != good { return 8; }
    if fs.write_all("probe.txt", bad[..]).is_err() { return 9; }
    if fs.read_text("probe.txt").is_ok() { return 10; }
    var r = io.BufReader(io.Cursor(bad[..]));
    var line = String();
    if r.read_line(line.&mut).is_ok() or line.len() != 0 { return 11; }
    _ = fs.remove("probe.txt");
    return 0;
}
)SL") == 0);
}

TEST_CASE("Arguments that are not UTF-8 are no text", "[driver][std][e2e][string]") {
  const std::string command = "./program \"$(printf 'a\\377')\" plain";
  CHECK(run_std_program("slang_std_argument_bytes", R"SL(import std.env;
fun main() -> i64 {
    if env.args_count() != 3 { return 1; }
    if env.arg(1).is_some() { return 2; }
    const raw = env.arg_bytes(1).unwrap_or([]);
    if raw.len() != 2 or raw[0] != 97 or raw[1] != 255 { return 3; }
    if env.arg(2).unwrap_or("") != "plain" { return 4; }
    if env.arg(3).is_some() or env.arg_bytes(3).is_some() { return 5; }
    return 0;
}
)SL",
                        command) == 0);
  // All of them as texts cannot be had, and leaving one out would go unnoticed.
  CHECK(run_std_program("slang_std_arguments_trap", R"SL(import std.env;
fun main() -> i64 { return env.args().len() as i64; }
)SL",
                        command + " 2> stderr.txt; grep -q RT0012 stderr.txt") == 0);
}

TEST_CASE("Coroutines share values that change through Mutex and atomics",
          "[driver][std][e2e][borrow][timing]") {
  // Both share the counter as a *T; lock() and fetch_add take *Self.
  CHECK(run_std_program("slang_share_test", R"SL(import std.sync;

fun add_locked(m: *sync.Mutex![i64], n: i64) {
    for _ <- 0..n {
        var g = m.lock();
        g.* += 1;
    }
}

fun add_atomic(a: *sync.Atomic![i64], n: i64) {
    for _ <- 0..n { _ = a.fetch_add(1); }
}

fun main() -> i32 {
    const m = sync.Mutex![i64](0);
    const a = cor add_locked(m.&, 100000);
    const b = cor add_locked(m.&, 100000);
    wait a;
    wait b;
    const total = m.lock().*;
    if total != 200000 { return 1; }
    const n = sync.Atomic![i64]();
    const c = cor add_atomic(n.&, 100000);
    const d = cor add_atomic(n.&, 100000);
    wait c;
    wait d;
    if n.load() != 200000 { return 2; }
    return 0;
}
)SL") == 0);

  // A cell or Rc belongs to the coroutine that made it.
  const std::string bump = "import std.core;\n"
                           "fun bump(c: *core.Cell![i64]) { c.set(c.get() + 1); }\n";
  CHECK(std_errors("slang_cell_cor_test", bump + "fun main() { const c = core.Cell(0); "
                                                 "const t = cor bump(c.&); wait t; }")
            .contains("S0043"));
  CHECK(std_errors("slang_rc_chan_test",
                   "import std.core;\nfun main() { const ch = Chan![core.Rc![i64]](cap: 1); "
                   "ch <- core.Rc![i64](1); }")
            .contains("S0043"));
}

TEST_CASE("A RefCell lends its value and checks the lending while running",
          "[driver][std][e2e][borrow]") {
  CHECK(run_std_program("slang_refcell_test", R"SL(import std.core;
import std.collections;

struct Node {
    value: i64;
    near: core.RefCell![collections.Vec![*Node]];
}

fun main() -> i32 {
    region r {
        const a = r.alloc(Node.{ value: 1, near: core.RefCell(collections.Vec![*Node]()) });
        const b = r.alloc(Node.{ value: 2, near: core.RefCell(collections.Vec![*Node]()) });
        a.near.borrow_mut().push(b);
        b.near.borrow_mut().push(a);
        var sum: i64 = 0;
        const g = a.near.borrow();
        for n <- g[..] { sum += n.value; }
        const h = a.near.borrow();
        if sum != 2 or h.len() != 1 { return 1; }
    }
    return 0;
}
)SL") == 0);
  // Writing while a reader still holds its guard stops the program (RT0013); the shell reports
  // SIGABRT as 134.
  CHECK(run_std_program("slang_refcell_conflict_test", R"SL(import std.core;
fun main() -> i32 {
    const c = core.RefCell(1);
    const r = c.borrow();
    var w = c.borrow_mut();
    w.* = 2;
    return r.* as i32;
}
)SL") == 134);
}

TEST_CASE("A container cannot change while a pointer into it is used", "[driver][std][borrow]") {
  const std::string head = "import std.core;\nimport std.collections;\n"
                           "fun main() -> i64 { var v = collections.Vec![i64](); "
                           "v.push(1); ";
  const auto first = [](const std::string& use) {
    return "match v.get(0) { core.Option.Some(p) => { " + use +
           " } core.Option.None => {} } return 0; }";
  };
  // push may move the elements, so p would point at freed memory.
  CHECK(
      std_errors("slang_vec_get_push_test", head + "const g = v.get(0); v.push(2); " +
                                                "match g { core.Option.Some(p) => { return p.*; } "
                                                "core.Option.None => {} } return 0; }")
          .contains("S0042"));
  CHECK(run_std_program("slang_vec_get_ok_test", head + first("return p.* - 1;")) == 0);
}

TEST_CASE("Every name in std is written in ASCII", "[driver][std][unicode]") {
  // Programs may name things in any script; std stays readable and typeable everywhere, as the
  // compiler's own sources do.
  namespace fs = std::filesystem;
  for (const auto& entry : fs::recursive_directory_iterator(SLANG_SOURCE_STD_DIR)) {
    if (entry.path().extension() != ".sl")
      continue;
    std::ifstream in(entry.path(), std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    slang::source::SourceBuffer buffer(entry.path().string(), text.str());
    slang::diag::DiagnosticEngine diag;
    slang::lexer::Lexer lexer(buffer, diag);
    for (const auto& token : lexer.tokenize_all()) {
      if (token.kind != slang::lexer::TokenKind::Identifier)
        continue;
      INFO(entry.path().string() << ": " << token.lexeme);
      CHECK(std::ranges::all_of(token.lexeme,
                                [](char c) { return static_cast<unsigned char>(c) < 0x80U; }));
    }
  }
}
