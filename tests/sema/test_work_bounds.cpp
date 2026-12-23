/// @file
/// @brief Which functions are known to be short.

#include "analyzed_source.hpp"

#include "slang/hir/work_bounds.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>

using namespace slang::sema_tests;

namespace {

/// @brief Declarations that the functions of the tests use.
constexpr const char* kHelpers = R"(
extern "C" fun labs(value: i64) -> i64;
struct Point { x: i64; y: i64; }
fun plain(a: i64) -> i64 { return a + 1; }
fun count(n: i64) -> i64 { var sum = 0; for i <- 0..n { sum += i; } return sum; }
)";

/// @brief Analyzes a function `f`.
/// @param declaration The function, which may use the helpers.
/// @return Its bound, or 0.
std::uint32_t bound_of(const std::string& declaration) {
  DiagnosticEngine diag;
  const HirModule mod = analyze_src(kHelpers + declaration, diag);
  INFO(declaration);
  REQUIRE_FALSE(diag.has_errors());
  for (const HirFunction& fn : mod.functions) {
    if (fn.name == "f" || fn.name.ends_with(".f"))
      return fn.work_bound;
  }
  FAIL("there is no function f");
  return 0;
}

} // namespace

TEST_CASE("Functions of a few steps have a bound", "[sema][work]") {
  const std::uint32_t small = bound_of("fun f(a: i64) -> i64 { return a; }");
  CHECK(small > 0);
  CHECK(bound_of("fun f(a: i64) -> i64 { return plain(a) * 2; }") >= small);
  CHECK(bound_of("fun f(p: *mut Point) { if p.x > 3 { p.y = p.x; } }") > 0);
  CHECK(bound_of("fun f(a: Option![i64]) -> i64 {"
                 " return match a { Option.Some(v) => v, Option.None => 0 }; }") > 0);
}

TEST_CASE("A small change keeps the bound, much more work does not", "[sema][work]") {
  const std::uint32_t before = bound_of("fun f(a: i64, b: i64) -> i64 { return a * b; }");
  CHECK(bound_of("fun f(a: i64, b: i64) -> i64 { return a * b + 1; }") == before);

  std::string sum = "a";
  for (int i = 0; i < 100; ++i)
    sum += " + b";
  CHECK(bound_of("fun f(a: i64, b: i64) -> i64 { return " + sum + "; }") > before);
}

TEST_CASE("The bound of a function covers those that it calls", "[sema][work]") {
  CHECK(bound_of("fun f(a: str, b: str) -> bool { return a == b; }") >=
        slang::hir::kRuntimeCallWork);
  CHECK(bound_of("fun g(a: str) -> bool { return a == \"x\"; }"
                 "fun f(a: str) -> bool { return g(a) or g(a); }") >=
        2 * slang::hir::kRuntimeCallWork);
}

TEST_CASE("Arithmetic that reports an overflow is short", "[sema][work]") {
  const char* const functions[] = {
      "fun f(a: i64) -> i64 { return a.checked_mul(2).unwrap_or(0); }",
      "fun f(a: i64) -> i64 { return a.wrapping_add(a.rotl(3)); }",
      "fun f(a: u64) -> u8 { return a.checked_as![u8]().unwrap_or(0); }",
      "fun f(a: u64) -> u64 { return a.trailing_zeros() + a.leading_zeros() + a.count_ones(); }",
  };
  for (const char* function : functions) {
    const std::uint32_t bound = bound_of(function);
    INFO(function);
    CHECK(bound > 0);
    CHECK(bound < slang::hir::kRuntimeCallWork);
  }
}

TEST_CASE("A look at a region costs less than an allocation", "[sema][work]") {
  CHECK(slang::hir::work_of_runtime_call("slang_rt_check_gen") * 16 <=
        slang::hir::work_of_runtime_call("slang_rt_region_alloc"));
}

TEST_CASE("What may take long has no bound", "[sema][work]") {
  const char* const functions[] = {
      // Loops, here and in what is called
      "fun f(n: i64) -> i64 { var i = n; for i > 0 { i -= 1; } return i; }",
      "fun f(n: i64) -> i64 { return count(n); }",
      // Recursion, direct and in a circle
      "fun f(n: i64) -> i64 { return if n == 0 { yield 0; } else { yield f(n - 1); }; }",
      R"(fun g(n: i64) -> i64 { return f(n); }
         fun f(n: i64) -> i64 { return if n == 0 { yield 0; } else { yield g(n - 1); }; })",
      // Functions that nobody knows
      "@[unsafe] fun f(n: i64) -> i64 { return labs(n); }",
      "fun f(g: *fun(i64) -> i64) -> i64 { return g.*(1); }",
      // Waiting
      "fun f(t: Task![i64]) -> i64 { return wait t; }",
      "fun f(c: Chan![i64]) { c <- 1; }",
      // Text of any length, and values that have to be destroyed
      "fun f(n: i64) -> String { return f\"{n}\"; }",
      "fun f(s: String) {}",
  };
  for (const char* function : functions) {
    INFO(function);
    CHECK(bound_of(function) == 0);
  }
}
