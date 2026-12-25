#include "../support/temp_dir.hpp"

#include "slang/ast/ast_printer.hpp"
#include "slang/ast/declarations.hpp"
#include "slang/ast/expressions.hpp"
#include "slang/diag/codes.hpp"
#include "slang/diag/diagnostic.hpp"
#include "slang/module/lockfile.hpp"
#include "slang/module/manifest.hpp"
#include "slang/module/module_graph.hpp"
#include "slang/parser/parser.hpp"
#include "slang/source/source_buffer.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <fstream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

using namespace slang::ast;
using namespace slang::diag;
using namespace slang::module;
using namespace slang::parser;
using namespace slang::source;

namespace {

ParseResult parse_src(std::string src, DiagnosticEngine& diag) {
  SourceBuffer buf("unit.sl", std::move(src));
  Parser p(buf, diag);
  return p.parse_program();
}

} // namespace

TEST_CASE("Parser enforces exact 10-level Pratt precedence and right-associative **",
          "[parser][expr]") {
  DiagnosticEngine diag;
  SourceBuffer buf("expr.sl", "1 + 2 * 3 ** 2 ** 3 as i64 - -4");
  Parser p(buf, diag);
  BumpArena arena;
  const Expr* expr = p.parse_single_expr(arena);

  CHECK_FALSE(diag.has_errors());
  // `**` is right-associative; `as` binds tighter than `**`; unary `-` binds tighter than `as`.
  const std::string dump = format_expr(expr);
  CHECK(dump == "(bin - (bin + (int 1) (bin * (int 2) (bin ** (int 3) (bin ** (int 2) (cast (int "
                "3) as i64))))) (unary - (int 4)))");
}

TEST_CASE(
    "Parser handles full top-level items, structs, enums, interfaces, generics, and doc comments",
    "[parser]") {
  const std::string src = R"(
import std.io as io;

/// 2D vector
pub packed struct Vec2![T: Numeric] {
    pub x: T;
    pub y: T;

    fun norm_sq(self: *Self) -> T {
        return self.x * self.x + self.y * self.y;
    }
}

enum Option![T] {
    Some(T),
    None,
}

interface Drop {
    fun drop(self: *mut Self);
}

type Idx = usize;
const MAX_N: usize = 64;
)";

  DiagnosticEngine diag;
  auto parsed = parse_src(src, diag);
  CHECK_FALSE(diag.has_errors());
  REQUIRE(parsed.program.imports.size() == 1);
  CHECK(parsed.program.imports[0].alias == "io");
  REQUIRE(parsed.program.items.size() == 5);

  const auto* st = std::get_if<StructDecl>(&parsed.program.items[0]->kind);
  REQUIRE(st != nullptr);
  CHECK(st->is_pub);
  CHECK(st->is_packed);
  CHECK(st->name == "Vec2");
  CHECK(st->doc_comment == " 2D vector");
  REQUIRE(st->generics.size() == 1);
  CHECK(st->generics[0].name == "T");
  REQUIRE(st->fields.size() == 2);
  REQUIRE(st->methods.size() == 1);

  const std::string ast_dump = format_ast(parsed.program);
  CHECK(ast_dump.contains("packed struct Vec2![T: Numeric]"));
  CHECK(ast_dump.contains("enum Option![T]"));
  CHECK(ast_dump.contains("interface Drop"));
}

TEST_CASE("Parser parses for <- loops, 3-clause loops, labels, then/finally, f-strings, regions, "
          "cor, and closures",
          "[parser][control]") {
  const std::string src = R"(
fun demo(items: []i64, ch: Chan![i64]) -> str {
    var acc = 0;
    :outer for idx, item <- items {
        if item < 0 { continue :outer; }
        acc += item;
    } then {
        acc += 1;
    } finally {
        ch <- acc;
    }

    for var i = 0; i < 10; i += 1 {
        acc += i;
    }

    const r = region work(cap: 4096) {
        const p = Point.{ x: 1, y: 2 };
        const t = cor compute@(region: work)(p.&);
        yield wait t;
    };

    const f = fun[acc, move ch](a: i64) -> i64 { return a + acc; };
    return f"acc={acc:x}, r={r:>4}, ch={'a'}";
}
)";

  DiagnosticEngine diag;
  auto parsed = parse_src(src, diag);
  CHECK_FALSE(diag.has_errors());
  REQUIRE(parsed.program.items.size() == 1);

  const std::string dump = format_ast(parsed.program);
  CHECK(dump.contains("(range idx, item <- (id items))"));
  CHECK(dump.contains("(then "));
  CHECK(dump.contains("(finally "));
  CHECK(dump.contains("(chan-send (id ch) (id acc))"));
  CHECK(dump.contains("(region work (cap (int 4096))"));
  CHECK(dump.contains("(closure [(id acc) (unary move (id ch))]"));
  CHECK(dump.contains("(fstr "));
  CHECK(dump.contains(":x)"));
  CHECK(dump.contains(":>4)"));
}

TEST_CASE("Parser recovers cleanly across multiple syntax errors", "[parser][diag]") {
  const std::string src = R"(
fun broken() -> i64 {
    const a = 1 + ;
    var b = 42;
    const s = f"bad={b:9q}";
    return b;
}
)";
  DiagnosticEngine diag;
  auto parsed = parse_src(src, diag);
  CHECK(diag.has_errors());
  CHECK(diag.error_count() >= 2);
  REQUIRE(parsed.program.items.size() == 1);
}

TEST_CASE("Module manifest parser and acyclic import DAG detector work accurately", "[module]") {
  const std::string toml = R"(
# Project manifest
[package]
name = "demo_app"
edition = "2026"
entry = "src"

[paths]
roots = ["src", "vendor"]

[dependencies]
math = "0.1.0"
)";
  auto m = parse_manifest(toml);
  REQUIRE(m.has_value());
  CHECK(m->package_name == "demo_app");
  CHECK(m->edition == "2026");
  REQUIRE(m->search_paths.size() == 2);
  CHECK(m->deps["math"] == "0.1.0");

  // Acyclic DAG: app -> math -> core
  std::map<std::string, ModuleNode> dag;
  dag["core"] = ModuleNode{.name = "core"};
  dag["math"] = ModuleNode{.name = "math", .imports = {"core"}};
  dag["app"] = ModuleNode{.name = "app", .imports = {"math", "core"}};
  auto order = resolve_module_order(dag);
  REQUIRE(order.has_value());
  REQUIRE(order->size() == 3);
  CHECK((*order)[0] == "core");
  CHECK((*order)[1] == "math");
  CHECK((*order)[2] == "app");

  // Cycle: a -> b -> a
  std::map<std::string, ModuleNode> cyclic;
  cyclic["a"] = ModuleNode{.name = "a", .imports = {"b"}};
  cyclic["b"] = ModuleNode{.name = "b", .imports = {"a"}};
  auto bad = resolve_module_order(cyclic);
  REQUIRE_FALSE(bad.has_value());
  CHECK(bad.error().from == "b");
  CHECK(bad.error().to == "a");
}

TEST_CASE("Lockfile parser and deterministic import directory resolver work accurately",
          "[module][lockfile]") {
  const std::string lock_toml = R"(
version = 1

[[package]]
name = "acme_crypto"
version = "0.4.1"
root = ".slang/vendor/acme_crypto-0.4.1/src"
deps = []

[[package]]
name = "json_extra"
version = "1.2.0"
root = ".slang/vendor/json_extra-1.2.0/src"
deps = ["acme_crypto"]
)";
  auto lf = parse_lockfile(lock_toml);
  REQUIRE(lf.has_value());
  CHECK(lf->version == 1);
  REQUIRE(lf->packages.size() == 2);
  CHECK(lf->packages[0].name == "acme_crypto");
  CHECK(lf->packages[0].version == "0.4.1");
  CHECK(lf->packages[0].root == ".slang/vendor/acme_crypto-0.4.1/src");
  CHECK(lf->packages[1].deps == std::vector<std::string>{"acme_crypto"});

  namespace fs = std::filesystem;
  const fs::path tmp = slang::test_support::unique_temp_dir("slang_mod_resolve_test");
  std::error_code ec;
  fs::remove_all(tmp, ec);
  fs::create_directories(tmp / "std/io", ec);
  fs::create_directories(tmp / "proj/app/math", ec);
  fs::create_directories(tmp / "proj/.slang/vendor/acme_crypto-0.4.1/src", ec);

  auto touch = [](const fs::path& p) {
    std::ofstream f(p);
    f << "pub fun noop() -> i64 { return 0; }\n";
  };
  touch(tmp / "std/io/io.sl");
  touch(tmp / "proj/app/math/ops.sl");
  touch(tmp / "proj/.slang/vendor/acme_crypto-0.4.1/src/crypto.sl");

  ModuleSearchConfig cfg;
  cfg.std_root = tmp / "std";
  cfg.project_root = tmp / "proj";
  cfg.manifest.deps["acme_crypto"] = "0.4.1";
  cfg.lockfile = *lf;

  auto r_std = resolve_import_directory("std.io", cfg);
  REQUIRE(r_std.has_value());
  CHECK(fs::equivalent(*r_std, tmp / "std/io"));

  auto r_loc = resolve_import_directory("app.math", cfg);
  REQUIRE(r_loc.has_value());
  CHECK(fs::equivalent(*r_loc, tmp / "proj/app/math"));

  auto r_pkg = resolve_import_directory("acme_crypto", cfg);
  REQUIRE(r_pkg.has_value());
  CHECK(fs::equivalent(*r_pkg, tmp / "proj/.slang/vendor/acme_crypto-0.4.1/src"));

  fs::remove_all(tmp, ec);
}

TEST_CASE("Parser errors name tokens as written and where a bracket opened", "[parser][diag]") {
  DiagnosticEngine diag;
  (void)parse_src("fun main() {\n    if true {\n        println(1);\n\n}\n", diag);
  REQUIRE(diag.diagnostics().size() == 1);
  const auto& open = diag.diagnostics().front();
  CHECK(open.message == "expected '}' closing block, found the end of the file");
  CHECK(open.hint == "the '{' it closes is on line 1");

  DiagnosticEngine same_line;
  (void)parse_src("fun main() { println(1, 2; }\n", same_line);
  REQUIRE(same_line.diagnostics().size() == 1);
  CHECK(same_line.diagnostics().front().message ==
        "expected ')' closing call arguments, found ';'");
  CHECK(same_line.diagnostics().front().hint.empty());

  DiagnosticEngine name;
  (void)parse_src("fun main() { const x = 1 y; }\n", name);
  REQUIRE(!name.diagnostics().empty());
  CHECK(name.diagnostics().front().message.contains("the name 'y'"));
}

TEST_CASE("A misspelled keyword gets a hint that names the keyword", "[parser][diag]") {
  const auto hint_for = [](std::string_view src) {
    DiagnosticEngine diag;
    (void)parse_src(std::string(src), diag);
    REQUIRE_FALSE(diag.diagnostics().empty());
    return diag.diagnostics().front().hint;
  };
  CHECK(hint_for("fun f() -> i64 { retrun 1; }\n") == "did you mean 'return'?");
  CHECK(hint_for("fun main() { if true { } elif false { } }\n") == "did you mean 'else'?");
  CHECK(hint_for("fucn main() { }\n") == "did you mean 'fun'?");
  CHECK(hint_for("struct P { x: i64; fum f(self: *Self) { } }\n") == "did you mean 'fun'?");
  // A name that is no keyword's slip keeps the usual hint.
  CHECK(!hint_for("fun main() { const x = 1 y; }\n").contains("did you mean"));
}

TEST_CASE("A program that is nested too deeply is reported once", "[parser][diag]") {
  const auto repeat = [](std::string_view text, std::size_t count) {
    std::string out;
    for (std::size_t i = 0; i < count; ++i)
      out += text;
    return out;
  };
  const auto body = [](const std::string& text) {
    return "fun main() { " + text + " }\n";
  };
  // What opens a level, what stands in the middle, and what closes it.
  const std::vector<std::array<std::string, 3>> shapes{
      {"(", "1", ")"},         {"[", "1", "]"},
      {"f(", "1", ")"},        {"-", "1", ""},
      {"wait ", "t", ""},      {"", "1", " + a"},
      {"", "a", " ** a"},      {"", "a", ".x"},
      {"", "a", "()"},         {"", "a", " as i64"},
      {"f\"{", "1", "}\""},    {"{", "", "}"},
      {"if true { ", "", "}"}, {"fun[]() { const g = ", "1", "; }"},
      {"for { ", "", "}"},     {":a for x { ", "", "}"},
      {":a { ", "", "}"},      {"const f = fun[]() { ", "", "};"},
  };
  for (const auto& [open, middle, close] : shapes) {
    CAPTURE(open, close);
    const auto nested = [&](std::size_t count) {
      const std::string text = repeat(open, count) + middle + repeat(close, count);
      return body(middle.empty() ? text : "const x = " + text + ";");
    };
    DiagnosticEngine fits;
    (void)parse_src(nested(200), fits);
    CHECK(fits.diagnostics().empty());
    DiagnosticEngine deep;
    (void)parse_src(nested(20'000), deep);
    REQUIRE(deep.diagnostics().size() == 1);
    CHECK(deep.diagnostics().front().code == Code::P0019);
  }
  for (const std::string& text :
       {"type T = " + repeat("[]", 20'000) + "i64;", "type T = " + repeat("*", 20'001) + "i64;",
        "type T = " + repeat("Option![", 20'000) + "i64" + repeat("]", 20'000) + ";",
        body("match 1 { " + repeat("A(", 20'000) + "_" + repeat(")", 20'000) + " => {} }"),
        // A chain below a chain: neither is too long alone.
        body("const x = (" + repeat("a + ", 600) + "a)" + repeat(" + a", 600) + ";")}) {
    DiagnosticEngine deep;
    (void)parse_src(text, deep);
    REQUIRE(deep.diagnostics().size() == 1);
    CHECK(deep.diagnostics().front().code == Code::P0019);
  }
  // Things beside each other are no levels.
  DiagnosticEngine wide;
  (void)parse_src(body(repeat("f((1 + 2), [3]); ", 2'000)), wide);
  CHECK(wide.diagnostics().empty());
}
