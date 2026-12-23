/// @file
/// @brief Compiled programs and C functions hand each other structs in the same way.
///
/// The functions here are compiled by a C++ compiler, which knows the rules of the system. Each
/// test calls one of them from a compiled program and directly, and compares.

#include "jit_support.hpp"

#include "slang/codegen/pass_pipeline.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstdint>
#include <expected>
#include <string>

// Found by their names, so they cannot be in a namespace. Their documentation would only repeat
// what the tests say.
/// @cond
extern "C" {

struct CPair {
  float x, y;
};

struct CMixed {
  std::int32_t count;
  float ratio;
  double scale;
};

struct CThreeFloats {
  float x, y, z;
};

struct CBytes {
  std::uint8_t bytes[5];
};

struct CTwoWords {
  std::int64_t low, high;
};

struct CBig {
  std::int64_t a;
  double b;
  CPair c;
};

std::int64_t test_c_pair(CPair p, float after) {
  return static_cast<std::int64_t>(p.x * 100 + p.y * 10 + after);
}

std::int64_t test_c_mixed(CMixed m) {
  return static_cast<std::int64_t>(m.count * 100 + m.ratio * 10 + m.scale);
}

std::int64_t test_c_bytes(CBytes b, std::int64_t after) {
  std::int64_t all = 0;
  for (const std::uint8_t each : b.bytes)
    all = all * 10 + each;
  return all * 10 + after;
}

std::int64_t test_c_big(std::int32_t before, CBig b, std::int32_t after) {
  return static_cast<std::int64_t>(std::int64_t{before} * 100'000 + b.a * 10'000 + b.b * 1000 +
                                   b.c.x * 100 + b.c.y * 10 + after);
}

// One integer register is left on x86-64 when the struct comes: it needs two and goes onto the
// stack, and the number behind it takes the register.
std::int64_t test_c_no_integer_register(std::int64_t a, std::int64_t b, std::int64_t c,
                                        std::int64_t d, std::int64_t e, CTwoWords s,
                                        std::int64_t after) {
  return ((((a * 10 + b) * 10 + c) * 10 + d) * 10 + e) * 1000 + s.low * 100 + s.high * 10 + after;
}

// Two are left for floats, of which the struct needs three on ARM.
std::int64_t test_c_no_float_register(float a, float b, float c, float d, float e, float f,
                                      CThreeFloats s, CThreeFloats t) {
  return static_cast<std::int64_t>((a + b + c + d + e + f) * 1'000'000 + s.x * 100'000 +
                                   s.y * 10'000 + s.z * 1000 + t.x * 100 + t.y * 10 + t.z);
}

CPair test_c_make_pair(float x) {
  return {.x = x, .y = x + 1};
}

CMixed test_c_make_mixed(std::int32_t count) {
  return {.count = count, .ratio = 2, .scale = 3};
}

CBytes test_c_make_bytes(std::uint8_t first) {
  return {.bytes = {first, 2, 3, 4, 5}};
}

CBig test_c_make_big(std::int64_t a, double b) {
  return {.a = a, .b = b, .c = {.x = 3, .y = 4}};
}

} // extern "C"

/// @endcond

namespace {

constexpr const char* kDeclarations = R"(
@[layout(c)] struct Pair { x: f32; y: f32; }
@[layout(c)] struct Mixed { count: i32; ratio: f32; scale: f64; }
@[layout(c)] struct ThreeFloats { x: f32; y: f32; z: f32; }
@[layout(c)] struct Bytes { bytes: [5]u8; }
@[layout(c)] struct TwoWords { low: i64; high: i64; }
@[layout(c)] struct Big { a: i64; b: f64; c: Pair; }
extern "C" fun test_c_pair(p: Pair, after: f32) -> i64;
extern "C" fun test_c_mixed(m: Mixed) -> i64;
extern "C" fun test_c_bytes(b: Bytes, after: i64) -> i64;
extern "C" fun test_c_big(before: i32, b: Big, after: i32) -> i64;
extern "C" fun test_c_no_integer_register(
    a: i64, b: i64, c: i64, d: i64, e: i64, s: TwoWords, after: i64) -> i64;
extern "C" fun test_c_no_float_register(
    a: f32, b: f32, c: f32, d: f32, e: f32, f: f32, s: ThreeFloats, t: ThreeFloats) -> i64;
extern "C" fun test_c_make_pair(x: f32) -> Pair;
extern "C" fun test_c_make_mixed(count: i32) -> Mixed;
extern "C" fun test_c_make_bytes(first: u8) -> Bytes;
extern "C" fun test_c_make_big(a: i64, b: f64) -> Big;
)";

/// @brief Runs statements that end with `return` in a compiled program.
/// @param body The statements. They may call the C functions above.
/// @return What they return, or what went wrong.
std::expected<std::int64_t, std::string> run(const std::string& body) {
  using slang::codegen::OptLevel;
  const auto level = GENERATE(OptLevel::O0, OptLevel::O2);
  return jit_run_i64(
      std::string(kDeclarations) + "@[unsafe]\nfun main() -> i64 {\n" + body + "\n}\n", level);
}

} // namespace

TEST_CASE("Structs reach C functions in registers", "[codegen][jit][c-abi]") {
  SECTION("two floats share a register") {
    CHECK(run("return test_c_pair(Pair.{ x: 1.0, y: 2.0 }, 3.0);") == test_c_pair({1, 2}, 3));
  }
  SECTION("an integer and a float share a register") {
    CHECK(run("return test_c_mixed(Mixed.{ count: 4, ratio: 5.0, scale: 6.0 });") ==
          test_c_mixed({4, 5, 6}));
  }
  SECTION("a size that no register has") {
    CHECK(run("return test_c_bytes(Bytes.{ bytes: [1, 2, 3, 4, 5] }, 6);") ==
          test_c_bytes({{1, 2, 3, 4, 5}}, 6));
  }
}

TEST_CASE("Structs reach C functions in memory", "[codegen][jit][c-abi]") {
  SECTION("too large for registers") {
    CHECK(run("return test_c_big(1, Big.{ a: 2, b: 3.0, c: Pair.{ x: 4.0, y: 5.0 } }, 6);") ==
          test_c_big(1, {2, 3, {4, 5}}, 6));
  }
  SECTION("too few registers left for integers") {
    CHECK(run("return test_c_no_integer_register("
              "1, 2, 3, 4, 5, TwoWords.{ low: 6, high: 7 }, 8);") ==
          test_c_no_integer_register(1, 2, 3, 4, 5, {6, 7}, 8));
  }
  SECTION("too few registers left for floats") {
    CHECK(run("return test_c_no_float_register(1.0, 1.0, 1.0, 1.0, 1.0, 1.0, "
              "ThreeFloats.{ x: 1.0, y: 2.0, z: 3.0 }, ThreeFloats.{ x: 4.0, y: 5.0, z: 6.0 });") ==
          test_c_no_float_register(1, 1, 1, 1, 1, 1, {1, 2, 3}, {4, 5, 6}));
  }
}

TEST_CASE("C functions give structs back", "[codegen][jit][c-abi]") {
  SECTION("in one register") {
    CHECK(run("const p = test_c_make_pair(7.0); return (p.x * 10.0 + p.y) as i64;") == 78);
  }
  SECTION("in registers of both kinds") {
    CHECK(run("const m = test_c_make_mixed(1);"
              "return m.count as i64 * 100 + (m.ratio * 10.0) as i64 + m.scale as i64;") == 123);
  }
  SECTION("of a size that no register has") {
    CHECK(run("const b = test_c_make_bytes(9); var all = 0;"
              "for each <- b.bytes { all = all * 10 + each as i64; }"
              "return all;") == 92'345);
  }
  SECTION("in memory") {
    CHECK(run("const b = test_c_make_big(1, 2.0);"
              "return b.a * 1000 + (b.b * 100.0) as i64 + (b.c.x * 10.0 + b.c.y) as i64;") == 1234);
  }
}
