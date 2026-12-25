/// @file
/// @brief One broken module for each rule of `docs/hir.md`.

#include "core_module.hpp"

#include "slang/diag/diagnostic.hpp"
#include "slang/hir/expressions.hpp"
#include "slang/hir/module.hpp"
#include "slang/hir/verifier.hpp"
#include "slang/hir/walk.hpp"
#include "slang/parser/parser.hpp"
#include "slang/source/source_buffer.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <variant>

using namespace slang;
using namespace slang::hir;

namespace {

/// @brief A correct module that a test then breaks.
class Subject {
public:
  explicit Subject(std::string source) : buffer_("verifier_test.sl", std::move(source)) {
    parser::Parser parser(buffer_, diag_);
    const auto parsed = parser.parse_program();
    mod = analyze_with_core("test", parsed.program, diag_);
    REQUIRE_FALSE(diag_.has_errors());
    REQUIRE(rule().empty());
  }

  /// @brief Returns the number of the broken rule, or an empty string.
  [[nodiscard]] std::string rule() const {
    const auto broken = find_broken_rule(mod);
    // "rule T1 of the HIR: ..."
    return broken.has_value() ? broken->substr(5, 2) : std::string{};
  }

  HirFunction& function(std::string_view name) {
    for (auto& fn : mod.functions) {
      if (fn.name == name)
        return fn;
    }
    FAIL("no function " << name);
    std::unreachable();
  }

  /// @brief Finds the first expression of a kind in `f`.
  template <typename Kind> HirExpr& find() {
    HirExpr* found = nullptr;
    for_each_expression(function("f").body.get(), [&](const HirExpr& e) {
      if (found == nullptr && std::holds_alternative<Kind>(e.kind))
        found = const_cast<HirExpr*>(&e);
    });
    REQUIRE(found != nullptr);
    return *found;
  }

  template <typename Kind> Kind& node() {
    return std::get<Kind>(find<Kind>().kind);
  }

  /// @brief Returns statement @p at of `f`.
  template <typename Kind> Kind& statement(std::size_t at) {
    return std::get<Kind>(function("f").body->stmts.at(at)->kind);
  }

  HirModule mod;

private:
  source::SourceBuffer buffer_;
  diag::DiagnosticEngine diag_;
};

} // namespace

TEST_CASE("HIR types are known and fit", "[hir][verifier]") {
  Subject left("fun f() { const a = 1; }");
  left.function("f").locals[0].type = left.mod.types.error_ty();
  CHECK(left.rule() == "T1");

  Subject param("fun f() { const a = 1; }");
  param.function("f").locals[0].type = param.mod.types.intern_type_param("T");
  CHECK(param.rule() == "T1");

  Subject other("fun f() { const a = 1; }");
  other.function("f").locals[0].type = other.mod.types.bool_ty();
  CHECK(other.rule() == "T2");

  Subject condition("fun f(a: bool, b: i64) { if a { } }");
  auto& ref = std::get<HirLocalRef>(condition.node<HirIf>().branches[0].condition->kind);
  ref.local_id = 1;
  condition.node<HirIf>().branches[0].condition->type = condition.mod.types.i64_ty();
  CHECK(condition.rule() == "T2");
}

TEST_CASE("HIR locals exist, live once, and keep their type", "[hir][verifier]") {
  const std::string source = "fun f(a: i64) { const b = a; const c = b; }";
  Subject missing(source);
  missing.node<HirLocalRef>().local_id = 99;
  CHECK(missing.rule() == "L1");

  Subject numbered(source);
  numbered.function("f").locals[1].id = 2;
  CHECK(numbered.rule() == "L1");

  Subject early(source);
  early.node<HirLocalRef>().local_id = 2;
  CHECK(early.rule() == "L2");

  Subject twice(source);
  twice.statement<HirLocalInit>(1).local_id = 1;
  CHECK(twice.rule() == "L2");

  Subject outside("fun f() { { const a = 1; } const b = 2; const c = b; }");
  outside.node<HirLocalRef>().local_id = 0;
  CHECK(outside.rule() == "L2");

  Subject read(source);
  read.find<HirLocalRef>().type = read.mod.types.bool_ty();
  CHECK(read.rule() == "L3");
}

TEST_CASE("HIR calls name a function and fit it", "[hir][verifier]") {
  const std::string source = "fun g(a: i64) -> i64 { return a; } fun f() { const a = g(1); }";
  Subject body(source);
  body.function("g").body = nullptr;
  CHECK(body.rule() == "F1");

  Subject name(source);
  name.node<HirCall>().callee_name = "h";
  CHECK(name.rule() == "F2");

  Subject count(source);
  count.node<HirCall>().args.clear();
  CHECK(count.rule() == "F3");

  Subject result(source);
  result.function("f").locals[0].type = result.mod.types.bool_ty();
  result.find<HirCall>().type = result.mod.types.bool_ty();
  CHECK(result.rule() == "F3");

  Subject closure("fun f(n: i64) { const g = fun[n]() -> i64 { return n; }; }");
  closure.node<HirClosure>().captures.clear();
  CHECK(closure.rule() == "F3");
}

TEST_CASE("HIR jumps lead somewhere and paths give values", "[hir][verifier]") {
  Subject nowhere("fun f() { for { break; } }");
  auto& loop = nowhere.statement<HirFor>(0);
  std::get<HirBreak>(loop.body->stmts[0]->kind).label = "away";
  CHECK(nowhere.rule() == "J1");

  Subject silent("fun f(a: bool) { const b = if a { yield 1; } else { yield 2; }; }");
  silent.node<HirIf>().else_block->stmts.clear();
  CHECK(silent.rule() == "J2");

  Subject end("fun f() -> i64 { return 1; }");
  end.function("f").body->stmts.clear();
  CHECK(end.rule() == "J3");
}

TEST_CASE("HIR matches cover every value", "[hir][verifier]") {
  const std::string source = "enum Maybe { Some(i64), None } fun f(a: Maybe) -> i64 "
                             "{ return match a { Maybe.Some(n) => n, Maybe.None => 0 }; }";
  Subject uncovered(source);
  uncovered.node<HirMatch>().arms.pop_back();
  CHECK(uncovered.rule() == "M1");

  Subject unknown(source);
  unknown.node<HirMatch>().arms[0].tag_value = 7;
  CHECK(unknown.rule() == "M1");

  Subject misplaced(source);
  for (auto& arm : misplaced.node<HirMatch>().arms) {
    for (auto& at : arm.bound_payload_indices)
      at = 3;
  }
  CHECK(misplaced.rule() == "M2");
}

TEST_CASE("HIR hands over owned values with a move", "[hir][verifier]") {
  Subject taken("fun f(a: String) { const b = move a; }");
  auto& init = taken.statement<HirLocalInit>(0).init;
  if (auto* move = std::get_if<HirUnary>(&init->kind))
    init = std::exchange(move->operand, nullptr);
  std::get<HirLocalRef>(init->kind).is_move = false;
  CHECK(taken.rule() == "O1");
}

TEST_CASE("Every way to hand over an owned value needs the move", "[hir][verifier]") {
  const auto* const source = GENERATE(
      "fun f(a: String) { var b = String(); b = move a; }",
      "fun g(s: String) {} fun f(a: String) { g(move a); }",
      "fun f(ch: Chan![String], a: String) { ch <- move a; }",
      "fun f(a: String) -> String { return move a; }",
      "fun f(a: String, c: bool) { const b = if c { yield move a; } else { yield String(); }; }",
      "struct Box { s: String; } fun f(a: String) { const b = Box.{ s: move a }; }",
      "fun f(a: String) { const b = (move a, 1); }");
  CAPTURE(source);
  Subject subject(source);
  int moves = 0;
  for_each_expression(subject.function("f").body.get(), [&](const HirExpr& e) {
    const auto* local = std::get_if<HirLocalRef>(&e.kind);
    if (local == nullptr || !local->is_move)
      return;
    const_cast<HirLocalRef*>(local)->is_move = false;
    ++moves;
  });
  CHECK(moves == 1);
  CHECK(subject.rule() == "O1");
}

TEST_CASE("HIR expressions are whole and make sense", "[hir][verifier]") {
  Subject missing("fun f(a: i64) { const b = a + 1; }");
  missing.node<HirBinary>().rhs = nullptr;
  CHECK(missing.rule() == "B1");

  Subject order("struct P { x: i64; y: i64; } "
                "fun f() { const a = P.{ y: 1, x: 2 }; }");
  CHECK(order.node<HirStructLit>().order == std::vector<std::uint32_t>{1, 0});
  order.node<HirStructLit>().order = {1, 1};
  CHECK(order.rule() == "B2");

  Subject target("fun f() { var a = 1; a = 2; }");
  target.statement<HirAssign>(1).target = std::make_unique<HirExpr>(HirExpr{
      .type = target.mod.types.i64_ty(), .span = {}, .kind = HirIntLit{.value = BigInt(1)}});
  CHECK(target.rule() == "E1");

  Subject field("struct P { x: i64; y: bool; } "
                "fun f(p: P) { const a = p.x; }");
  field.node<HirField>().field_index = 1;
  CHECK(field.rule() == "E2");

  Subject parts("struct P { x: i64; y: bool; } "
                "fun f() { const a = P.{ x: 1, y: true }; }");
  parts.node<HirStructLit>().fields.pop_back();
  CHECK(parts.rule() == "E3");

  Subject lent("struct P { x: u8; y: u8; } "
               "fun f(p: P) { const a = p.x.&; }");
  std::ranges::find(lent.mod.structs, "P", &HirStruct::name)->is_packed = true;
  CHECK(lent.rule() == "E4");
}
