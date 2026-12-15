/// @file
/// @brief The standard library, run through the driver.

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "slang/driver/driver.hpp"
#include "std_program.hpp"

using namespace slang::driver;
using namespace slang::support;

TEST_CASE("Pure-simple_lang std.{core,collections,io,env,sync} work E2E",
          "[driver][std][e2e]")
{
    namespace fs = std::filesystem;
    const fs::path std_dir = SLANG_SOURCE_STD_DIR;

    const fs::path tmp = fs::temp_directory_path() / "slang_std_phase3_test";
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
          << "    var v = collections.Vec![i64](4);\n"
          << "    v.push(30);\n"
          << "    v.push(10);\n"
          << "    v.push(20);\n"
          << "    v.sort_by(core.compare![i64]);\n"
          << "    const v0 = match v.get(0) {\n"
          << "        core.Option.Some(x) => x.*,\n"
          << "        core.Option.None => 0,\n"
          << "    };\n\n"
          << "    var hm = collections.HashMap![str, i64](8);\n"
          << "    hm.insert(\"alpha\", 7);\n"
          << "    hm.insert(\"beta\", 13);\n"
          << "    const hv = match hm.get(\"alpha\") {\n"
          << "        core.Option.Some(x) => x.*,\n"
          << "        core.Option.None => 0,\n"
          << "    };\n\n"
          << "    var dq = collections.Deque![i64](4);\n"
          << "    dq.push_back(5);\n"
          << "    dq.push_front(2);\n"
          << "    const dq_f = match dq.pop_front() {\n"
          << "        core.Option.Some(x) => x,\n"
          << "        core.Option.None => 0,\n"
          << "    };\n\n"
          << "    var hp = collections.BinaryHeap![i64](4);\n"
          << "    hp.push(3);\n"
          << "    hp.push(9);\n"
          << "    hp.push(1);\n"
          << "    const hp_top = match hp.pop() {\n"
          << "        core.Option.Some(x) => x,\n"
          << "        core.Option.None => 0,\n"
          << "    };\n\n"
          << "    var sb = String();\n"
          << "    sb.push_str(\"ok\");\n\n"
          << "    var cur = io.Cursor(sb.as_str().as_bytes());\n"
          << "    const has_cwd = env.cwd().is_ok();\n\n"
          << "    var mu = sync.Mutex![i64](40);\n"
          << "    {\n"
          << "        var g = mu.lock();\n"
          << "        g.set(g.get().* + 2);\n"
          << "    }\n"
          << "    const mu_v = mu.lock().get().*;\n\n"
          << "    var at = sync.AtomicI64(5);\n"
          << "    at.fetch_add(3);\n\n"
          << "    const cwd_bonus: i64 = if has_cwd { yield 1; } else { yield 0; };\n"
          << "    return v0 + hv + dq_f + hp_top + (cur.position() as i64) + (sb.len() as i64) + mu_v + at.load() + cwd_bonus;\n"
          << "}\n";
    }

    const fs::path exe_out = tmp / "std_test_bin";
    DriverOptions opts;
    opts.build_exe = true;
    opts.dump_tokens = false;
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
          "[driver][std][e2e][ownership]")
{
    // Destructors append their id as a digit to `log`; a non-zero result names
    // the first failed check. Every D shares `log`, so it is a Cell.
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
        v.sort_by(by_id);
        if log.get() != 0 { return 1; }
        v.set(1, mk(7, l));
        if log.get() != 2 { return 2; }
        match v.pop() { core.Option.Some(d) => { if d.id != 3 { return 3; } } core.Option.None => {} }
        if log.get() != 23 { return 4; }
        match v.get(0) { core.Option.Some(p) => { if p.id != 1 { return 5; } } core.Option.None => { return 6; } }
    }
    if log.get() != 2371 { return 7; }

    log.set(0);
    {
        var m = collections.HashMap![str, D]();
        for var i: i64 = 0; i < 2; i += 1 { m.insert("a", mk(i + 1, l)); }
        m.insert("b", mk(3, l));
        if log.get() != 1 { return 8; }
        match m.remove("b") { core.Option.Some(d) => { if d.id != 3 { return 9; } } core.Option.None => { return 10; } }
        if m.contains("b") or log.get() != 13 { return 11; }
    }
    if log.get() != 132 { return 12; }

    var h = collections.HashMap![i64, i64]();
    for var i: i64 = 0; i < 2000; i += 1 { h.insert(i, i * 2); h.remove(i - 3); }
    if h.len() != 3 or h.capacity > 64 { return 13; }

    log.set(0);
    {
        var q = collections.Deque![D](2);
        q.push_back(mk(1, l)); q.push_back(mk(2, l)); q.push_front(mk(3, l));
        q.pop_front();
        if log.get() != 3 { return 14; }
        const r = core.Rc![D](mk(5, l));
        const r2 = r.clone();
        if r2.get().id != 5 { return 15; }
        var mu = sync.Mutex![D](mk(6, l));
        mu.lock().set(mk(8, l));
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
    collections.sort(nums.&mut);
    if nums.get_unchecked(0).* != 1 { return 19; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("std.fs reads, writes, and replaces files without leaving debris",
          "[driver][std][e2e][fs]")
{
    // A non-zero result names the first failed check; 99 is an I/O error.
    CHECK(run_std_program("slang_std_fs_test", R"SL(import std.core;
import std.collections;
import std.env;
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
    fs.write_all(a, "hello".as_bytes())?;
    fs.append_all(a, " world".as_bytes())?;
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
        if f.pwrite(1, str_ptr("AB"), 2)? != 2 { return Res.Ok(9); }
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

TEST_CASE("std containers allocate from the active region",
          "[driver][std][e2e][regions]")
{
    CHECK(run_std_program("slang_std_region_test", R"SL(import std.core;
import std.collections;

struct D {
    log: *mut i64;
    fun drop(self: *mut Self) { self.log.* += 1; }
}
fun build(n: i64) -> collections.HashMap![i64, collections.Vec![i64]] {
    var m = collections.HashMap![i64, collections.Vec![i64]]();
    for var i: i64 = 0; i < n; i += 1 {
        var v = collections.Vec![i64]();
        for var j: i64 = 0; j < i; j += 1 { v.push(j); }
        m.insert(i, move v);
    }
    return m;
}
fun work(out: Chan![i64]) {
    var v = collections.Vec![i64]();
    for var i: i64 = 0; i < 1000; i += 1 { v.push(i); }
    out <- if v.arena.is_region() { yield -1; } else { yield v.len() as i64; };
}

fun main() -> i64 {
    var log: i64 = 0;
    var outer = collections.Vec![i64]();
    region {
        // A callee gets a region only when the call hands it one.
        const plain = build(2);
        if plain.arena.is_region() { return 9; }
        const m = build@(region: active_region())(50);
        if not m.arena.is_region() { return 1; }
        match m.get(40) {
            core.Option.Some(v) => { if not v.arena.is_region() or v.len() != 40 { return 2; } }
            core.Option.None => { return 3; }
        }
        // Elements are still destroyed, and a container from outside stays there.
        var d = collections.Vec![D]();
        for var i = 0; i < 20; i += 1 { d.push(D.{ log: log.&mut }); outer.push(i as i64); }
        if outer.arena.is_region() { return 4; }
        var q = collections.Deque![i64](2);
        for var i: i64 = 0; i < 9; i += 1 { q.push_front(i); }
        match q.pop_back() { core.Option.Some(x) => { if x != 0 { return 5; } } core.Option.None => { return 6; } }
        // A coroutine must not allocate from the region of its spawner.
        const ch = Chan![i64](1);
        cor work(ch);
        const n = <-ch;
        if n != 1000 { return 7; }
    }
    if log != 20 or outer.len() != 20 { return 8; }
    return 0;
}
)SL") == 0);

    // A container moved into one that lives longer is copied out of the
    // region, since the callee may keep it.
    CHECK(run_std_program("slang_std_region_stale_test", R"SL(import std.core;
import std.collections;
fun main() -> i64 {
    var outer = collections.Vec![collections.Vec![i64]]();
    region { var t = collections.Vec![i64](); t.push(7); outer.push(move t); }
    match outer.get(0) {
        core.Option.Some(v) => { return v.as_slice().len() as i64; }
        core.Option.None => { return 0; }
    }
}
)SL") == 1);
}

TEST_CASE("Buffered readers and writers wrap any reader or writer",
          "[driver][std][e2e][io]")
{
    CHECK(run_std_program("slang_std_buffered_io_test", R"SL(import std.core;
import std.collections;
import std.fs;
import std.io;

/// Hands out one byte per read.
struct Trickle {
    src: io.Cursor;
    pub fun read(self: *mut Self, buf: *mut u8, len: usize) -> core.Result![usize, io.IoError] { return self.src.read(buf, 1); }
}
/// Accepts two bytes per write and fails once `left` runs out.
struct Choppy {
    out: *mut collections.ByteBuf;
    left: i64;
    @[unsafe]
    pub fun write(self: *mut Self, src: *u8, len: usize) -> core.Result![usize, io.IoError] {
        if self.left == 0 { return core.Result.Err(io.IoError.BrokenPipe); }
        self.left -= 1;
        const n: usize = if len < 2 { yield len; } else { yield 2; };
        self.out.push_bytes(slice_from_raw![u8](src, n));
        return core.Result.Ok(n);
    }
    pub fun flush(self: *mut Self) -> core.Result![(), io.IoError] { return core.Result.Ok(()); }
}

@[unsafe]
fun run() -> core.Result![i64, io.IoError] {
    var r = io.BufReader(Trickle.{ src: io.Cursor("one\r\ntwo\n\nlast".as_bytes()) }, 3);
    var line = String();
    var lines: i64 = 0;
    for r.read_line(line.&mut)? { lines += 1; line.push_str("|"); }
    if lines != 4 or line.as_str() != "one|two||last|" { return core.Result.Ok(1); }

    var cur = io.Cursor("abcdef".as_bytes());
    var br = io.BufReader(cur.&mut, 4);
    var got: i64 = 0;
    br.read_exact(got.&mut as *mut u8, 5)?;
    if got != 0x6564636261 or br.peek_byte()? != 102 or br.read_byte()? != 102 or br.read_byte()? != -1 { return core.Result.Ok(2); }
    match br.read_exact(got.&mut as *mut u8, 1) { core.Result.Ok(_) => { return core.Result.Ok(3); } core.Result.Err(_) => {} }

    var sink = collections.ByteBuf();
    {
        var w = io.BufWriter(Choppy.{ out: sink.&mut, left: 100 }, 8);
        w.write_str("hello ")?; w.write_str("wide world, ")?; w.write_str("bye")?;
    }
    if sink.as_str() != "hello wide world, bye" { return core.Result.Ok(4); }
    sink.clear();
    {
        var w = io.BufWriter(Choppy.{ out: sink.&mut, left: 2 }, 8);
        w.write_str("abcdef")?;
        match w.flush() { core.Result.Ok(_) => { return core.Result.Ok(5); } core.Result.Err(_) => {} }
        w.inner.left = 9;
        w.flush()?;
    }
    if sink.as_str() != "abcdef" { return core.Result.Ok(6); }

    {
        var f = fs.File.create("buf.txt")?;
        var w = io.BufWriter(f.&mut);
        w.write_str("via pointer")?;
        w.flush()?;
        f.seek(io.SeekFrom.Start(0))?;
        var back = io.BufReader(move f);
        line.clear();
        back.read_line(line.&mut)?;
        if line.as_str() != "via pointer" { return core.Result.Ok(7); }
    }
    return core.Result.Ok(0);
}
fun main() -> i64 { return match run() { core.Result.Ok(n) => n, core.Result.Err(_) => 99, }; }
)SL") == 0);
}

TEST_CASE("Enum methods and the Option and Result helpers move their payloads",
          "[driver][std][e2e][enum]")
{
    CHECK(run_std_program("slang_std_enum_methods_test", R"SL(import std.core;
import std.collections;

struct D { id: i64; log: *mut i64; fun drop(self: *mut Self) { self.log.* = self.log.* * 10 + self.id; } }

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

    var log: i64 = 0;
    const l = log.&mut;
    {
        var v = collections.Vec![D]();
        v.push(D.{ id: 1, log: l });
        const kept = v.pop().unwrap_or(D.{ id: 2, log: l });
        if l.* != 2 or kept.id != 1 { return 7; }
        const other = v.pop().unwrap_or(D.{ id: 3, log: l });
        if l.* != 2 or other.id != 3 { return 8; }
        const some = core.Option![D].Some(D.{ id: 4, log: l });
        const r = (move some).ok_or(5);
        if r.is_err() { return 9; }
    }
    if l.* != 2431 { return 10; }
    return 0;
}
)SL") == 0);
}

TEST_CASE("std hands out owned Strings and keys maps by them",
          "[driver][std][e2e][string]")
{
    CHECK(run_std_program("slang_std_string_test", R"SL(import std.core;
import std.collections;
import std.env;
import std.fs;
import std.io;
import std.json;

@[unsafe]
fun main() -> i32 {
    var table = collections.HashMap![String, i64]();
    for i <- 0..40 { table.insert(f"key{i}", i); }
    table.insert(String("key7"), 70);
    if table.len() != 40 { return 1; }
    const seven = match table.get(String("key7")) { core.Option.Some(p) => p.*, core.Option.None => -1, };
    if seven != 70 { return 2; }
    _ = table.remove(String("key3"));
    if table.contains(String("key3")) { return 3; }
    const map_json = match json.encode(table.&) { core.Result.Ok(s) => move s, core.Result.Err(_) => String("x"), };
    if map_json.len() < 100 { return 12; }

    var names = collections.Vec![String]();
    names.push(String("b")); names.push(String("a")); names.push(String("c"));
    collections.sort![String](names.&mut);
    const first = names.pop().unwrap_or(String());
    if first != "c" { return 13; }

    if env.get("SLANG_DOES_NOT_EXIST").is_some() { return 4; }
    if env.get("PATH").is_none() { return 5; }
    const here = env.cwd().unwrap_or(String());
    if here.len() == 0 { return 6; }

    const good = "h\u{e9}\n";
    const bad: [3]u8 = [104, 255, 10];
    if fs.write_all("probe.txt", good.as_bytes()).is_err() { return 7; }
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

TEST_CASE("Coroutines share values that change through Mutex and atomics",
          "[driver][std][e2e][borrow]")
{
    // Both share the counter as a *T; lock() and fetch_add take *Self.
    CHECK(run_std_program("slang_share_test", R"SL(import std.core;
import std.sync;

fun add_locked(m: *sync.Mutex![i64], n: i64) {
    for i <- 0..n {
        var g = m.lock();
        g.get_mut().* += 1;
    }
}

fun add_atomic(a: *sync.AtomicI64, n: i64) {
    for i <- 0..n { _ = a.fetch_add(1); }
}

fun main() -> i32 {
    const m = sync.Mutex![i64](0);
    const a = cor add_locked(m.&, 100000);
    const b = cor add_locked(m.&, 100000);
    wait a;
    wait b;
    const total = m.lock().get().*;
    if total != 200000 { return 1; }
    const n = sync.AtomicI64(0);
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
    CHECK(std_errors("slang_cell_cor_test",
                     bump + "fun main() { const c = core.Cell(0); "
                            "const t = cor bump(c.&); wait t; }")
              .find("S0043") != std::string::npos);
    CHECK(std_errors("slang_rc_chan_test",
                     "import std.core;\nfun main() { const ch = Chan![core.Rc![i64]](1); "
                     "ch <- core.Rc![i64](1); }")
              .find("S0043") != std::string::npos);
}

TEST_CASE("A RefCell lends its value and checks the lending while running",
          "[driver][std][e2e][borrow]")
{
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
        a.near.borrow_mut().get_mut().push(b);
        b.near.borrow_mut().get_mut().push(a);
        var sum: i64 = 0;
        const g = a.near.borrow();
        for n <- g.get().as_slice() { sum += n.value; }
        const h = a.near.borrow();
        if sum != 2 or h.get().len() != 1 { return 1; }
    }
    return 0;
}
)SL") == 0);
    // Writing while a reader still holds its guard stops the program
    // (RT0013); the shell reports SIGABRT as 134.
    CHECK(run_std_program("slang_refcell_conflict_test", R"SL(import std.core;
fun main() -> i32 {
    const c = core.RefCell(1);
    const r = c.borrow();
    var w = c.borrow_mut();
    w.get_mut().* = 2;
    return r.get().* as i32;
}
)SL") == 134);
}

TEST_CASE("A container cannot change while a pointer into it is used",
          "[driver][std][borrow]")
{
    const std::string head = "import std.core;\nimport std.collections;\n"
                             "fun main() -> i64 { var v = collections.Vec![i64](); "
                             "v.push(1); ";
    const auto first = [](const std::string& use) {
        return "match v.get(0) { core.Option.Some(p) => { " + use +
               " } core.Option.None => {} } return 0; }";
    };
    // push may move the elements, so p would point at freed memory.
    CHECK(std_errors("slang_vec_get_push_test",
                     head + "const g = v.get(0); v.push(2); " +
                         "match g { core.Option.Some(p) => { return p.*; } "
                         "core.Option.None => {} } return 0; }")
              .find("S0042") != std::string::npos);
    CHECK(run_std_program("slang_vec_get_ok_test",
                          head + first("return p.* - 1;")) == 0);
}
