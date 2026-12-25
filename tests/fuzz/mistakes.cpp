/// @file
/// @brief The mistakes, and the constructs that they are put into.
///
/// A phase that adds a rule to the language adds a way to break it to kRules, and one that adds a
/// construct with statements in it adds that to kAround.

#include "mistakes.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace slang::fuzz {
namespace {

/// @brief A way to break a rule.
struct Rule {
  std::string_view code;
  /// Statements that need nothing around them. `<%wrong%right%>` is the only difference between the
  /// mistake and the valid program.
  std::string_view text;
};

constexpr std::array kRules{
    Rule{"S0001", R"({ const q = 1; const <%q%s%> = 2; })"},
    Rule{"S0004", R"({ const q: i8 = <%200%100%>; _ = q; })"},
    Rule{"S0005", R"({ <%const%var%> q = 1; q = 2; _ = q; })"},
    Rule{"S0005", R"({ const q = fun(s: i64) -> i64 { <%s += 1;%%> return s; }; _ = q(1); })"},
    Rule{"S0005",
         R"({ const q = 1; const s = fun[q]() -> i64 { <%q += 1;%%> return q; }; _ = s(); })"},
    Rule{"S0006", R"({ const q = 1; _ = <%s%q%>; })"},
    Rule{"S0009", R"({ const q = collections.Vec![i64<%, i64%%>](); _ = q.len(); })"},
    Rule{"S0010", R"({ const q: i64 = <%"a"%1%>; _ = q; })"},
    Rule{"S0010", R"({ var q = 1; q = <%true%2%>; _ = q; })"},
    Rule{"S0010", R"(if <%1%true%> { println("q"); })"},
    Rule{"S0010", R"({ const q = fun() -> i64 { return <%"a"%1%>; }; _ = q(); })"},
    Rule{"S0011", R"({ const q = fun() { <%break%return%>; }; q(); })"},
    Rule{
        "S0012",
        R"({ const q = String("a"); const s = <%move q%String(q as str)%>; println(s[..]); println(q[..]); })"},
    Rule{
        "S0012",
        R"({ const q = String("a"); for _ <- 0..2 { const s = <%move q%String(q as str)%>; println(s[..]); } })"},
    Rule{
        "S0012",
        R"({ const q = String("a"); if q[..].len() == 2 { const s = <%move q%String(q as str)%>; println(s[..]); } println(q[..]); })"},
    Rule{"S0016", R"({ _ = pick![i64](true, 1<%%, 2%>); })"},
    Rule{"S0016", R"({ const q = collections.Vec![i64](<%%cap: %>1); _ = q.len(); })"},
    Rule{"S0017", R"({ const q = Both![i64, i64].{ a: 1<%%, b: 2%> }; _ = q.a; })"},
    Rule{"S0023", R"({ const q = String("a"); const s = <%q%move q%>; println(s[..]); })"},
    Rule{
        "S0024",
        R"({ const q = String("a"); const s = fun[move q]() -> String { return <%q%String(q as str)%>; }; println(s()[..]); })"},
    Rule{
        "S0027",
        R"({ const q: Option![i64] = Option.None; match q { Option.Some(a<%, b%%>) => { _ = a; } Option.None => {} } })"},
    Rule{"S0030", R"({ const q = Both![i64, i64].{ a: 1, b: 2 }; _ = q.<%c%b%>; })"},
    Rule{
        "S0032",
        R"({ const q = fun(s: bool) -> i64 { if s { return 1; } <%%return 2;%> }; _ = q(true); })"},
    Rule{
        "S0033",
        R"({ const q: Option![i64] = Option.None; match q { Option.Some(s) => { _ = s; } <%%Option.None => {}%> } })"},
    Rule{"S0034", R"({ _ = <%"a"%1%> as i64; })"},
    Rule{
        "S0037",
        R"({ const q = fun() -> core.Result![i64, str] { return core.Result.Ok(1); }; <%%_ = %>q(); })"},
    Rule{"S0037", R"({ const q = 1; <%%_ = %>q + 1; })"},
    Rule{"S0041",
         R"({ var q = "a"; { const s = f"{1}"; <%q = s[..];%println(s[..]);%> } println(q); })"},
    Rule{
        "S0041",
        R"({ const q = fun() -> str { <%const s = f"{1}"; return s[..];%return "a";%> }; println(q()); })"},
    Rule{
        "S0041",
        R"({ var q = collections.Vec![*i64](); { const s = 1; <%q.push(s.&);%_ = s;%> } println(f"{q.len()}"); })"},
    Rule{
        "S0042",
        R"({ var q = collections.Vec![i64](); q.push(1); const s = q[..]; <%q.push(2);%%> _ = s[0]; })"},
    Rule{"S0042", R"({ var q = String("a"); const s = q[..]; <%q.clear();%%> println(s); })"},
    Rule{"S0042", R"({ var q = 1; const s = q.&; <%q = 2;%%> _ = s.*; })"},
    Rule{"S0042", R"({ var q = 1; const s = q.&mut; <%_ = q;%%> s.* = 2; })"},
    Rule{
        "S0042",
        R"({ var q = collections.Vec![i64](); q.push(1); for s <- q[..] { <%q.push(s)%_ = s%>; } })"},
    Rule{
        "S0043",
        R"({ const q = core.Cell(1); const s = fun[<%q.&%%>]() -> i64 { return 1; }; const t = cor s(); _ = wait t; _ = q.get(); })"},
    Rule{"S0051", R"({ const q = collections.Vec![i64](); _ = q.<%length%len()%>; })"},
    Rule{"S0056", R"({ const q = collections.Vec![i64](<%size%cap%>: 1); _ = q.len(); })"},
    Rule{"S0056", R"({ const q = fun(s: i64) -> i64 { return s; }; _ = q(<%s: %%>1); })"},
    Rule{"S0058", R"({ const q = 1; println(f"{q:<%.2f%>8x%>}"); })"},
    Rule{"S0058", R"({ const q = String("a"); println(f"{q:<%+%*^%>9}"); })"},
    Rule{"P0017",
         R"({ const q = fun(<%...%%>s: []i64) -> usize { return s.len(); }; _ = q([1]); })"},
    Rule{
        "P0017",
        R"({ const q = fun(s: []i64) -> usize { return s.len(); }; const s = [1, 2]; _ = q(<%...%%>s[..]); })"},
    Rule{"P0016", R"({ const q = fun(s: i64<% = 1%%>) -> i64 { return s; }; _ = q(1); })"},
};

/// @brief A construct with statements in it.
struct Around {
  /// Stands where the statements stood. They replace `@`, if it is here.
  std::string_view statement;
  /// Declaration outside of every function, or empty.
  std::string_view declaration = {};
};

/// `#` becomes a number, so that names differ.
constexpr std::array kAround{
    Around{"{ @ }"},
    Around{"if true { @ }"},
    Around{"if false { _ = 1; } else { @ }"},
    Around{"for i# <- 0..2 { @ }"},
    Around{"for true { @ break; }"},
    Around{"match 1 { 1 => { @ } _ => {} }"},
    Around{"match 1 { 2 => {} _ => { @ } }"},
    Around{"region r# { @ }"},
    Around{"{ const c# = fun() { @ }; c#(); }"},
    Around{"{ const c# = fun(x#: i64) -> i64 { @ return x#; }; _ = c#(1); }"},
    Around{"{ const y# = if true { @ yield 1; } else { yield 2; }; _ = y#; }"},
    Around{"w#();", "fun w#() { @ }"},
    Around{"w#(1);", "fun w#![T](x: T) { @ _ = x; }"},
    Around{"{ const s# = W#.{ n: 1 }; s#.run(); }",
           "struct W# { n: i64; fun run(self: *Self) { @ _ = self.n; } }"},
    Around{"{ const s# = W#![i64].{ n: 1 }; s#.run(); }",
           "struct W#![T] { n: T; fun run(self: *Self) { @ } }"},
    Around{"{ const s# = W#.{ n: 1 }; _ = s#.n; }",
           "struct W# { n: i64; fun drop(self: *mut Self) { @ } }"},
    Around{"w#();", "fun w#(x#: i64 = { @ yield 1; }) { _ = x#; }"},
    Around{"w#(1);", "fun w#(x#: i64, y#: i64 = { @ yield x#; }) { _ = y#; }"},
    Around{"{ const t# = cor w#(); _ = wait t#; }", "fun w#() -> i64 { @ return 1; }"},
};

/// Stands in front of the mistake, to find its line.
constexpr char kMark = '\1';

/// @brief Replaces every place of a text in another.
/// @param text Text to change.
/// @param from What to replace.
/// @param to What to put there.
/// @return The changed text.
std::string replaced(std::string text, std::string_view from, std::string_view to) {
  for (std::size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size())
    text.replace(at, from.size(), to);
  return text;
}

/// @brief Takes one side of `<%wrong%right%>`.
/// @param text Statements of a rule.
/// @param wrong Which side.
/// @return Statements without the marks.
std::string one_side(std::string_view text, bool wrong) {
  const std::size_t start = text.find("<%");
  const std::size_t middle = text.find('%', start + 2);
  const std::size_t end = text.find("%>", middle + 1);
  return std::string(text.substr(0, start)) +
         std::string(wrong ? text.substr(start + 2, middle - start - 2)
                           : text.substr(middle + 1, end - middle - 1)) +
         std::string(text.substr(end + 2));
}

/// @brief Finds the lines of a generated program where a statement starts.
/// @param program Its source.
/// @return Where each of them starts.
std::vector<std::size_t> statement_starts(std::string_view program) {
  constexpr std::array<std::string_view, 6> kStarts{"const ", "var ",   "if ",
                                                    "for ",   "match ", "println("};
  std::vector<std::size_t> starts;
  for (std::size_t at = 0; at < program.size();) {
    const std::size_t end = std::min(program.find('\n', at), program.size());
    std::string_view line = program.substr(at, end - at);
    const std::size_t blanks = std::min(line.find_first_not_of(' '), line.size());
    line.remove_prefix(blanks);
    if (blanks != 0 &&
        std::ranges::any_of(kStarts, [line](auto start) { return line.starts_with(start); }))
      starts.push_back(at);
    at = end + 1;
  }
  return starts;
}

} // namespace

Tally empty_mistake_tally() {
  Tally tally;
  for (const Rule& rule : kRules)
    tally[rule.text] = 0;
  for (const Around& around : kAround)
    tally[around.statement] = 0;
  return tally;
}

Mistake make_mistake(Choices& choices, Tally& tally) {
  const Rule& rule = kRules[choices.below(kRules.size())];
  ++tally[rule.text];
  std::string text = std::string("\n") + kMark + "%\n";
  std::string declarations;
  for (std::uint32_t i = choices.below(5); i > 0; --i) {
    const Around& around = kAround[choices.below(kAround.size())];
    ++tally[around.statement];
    const std::string number = std::to_string(i);
    const auto fill = [&](std::string_view pattern) {
      return replaced(replaced(std::string(pattern), "#", number), "@", text);
    };
    if (!around.declaration.empty())
      declarations += fill(around.declaration) + "\n";
    text = fill(around.statement);
  }
  std::string program = generate_program(choices);
  const auto starts = statement_starts(program);
  const std::size_t at = starts.empty()
                             ? program.rfind('}')
                             : starts[choices.below(static_cast<std::uint32_t>(starts.size()))];
  program.insert(at, text + "\n");
  program = "import std.core; import std.collections;\n" + program + declarations;

  const std::size_t mark = program.find(kMark);
  const auto with = [&](bool wrong) {
    std::string whole = program;
    return whole.replace(mark, 2, one_side(rule.text, wrong));
  };
  return {.wrong = with(true),
          .right = with(false),
          .code = rule.code,
          .line = 1 + static_cast<std::size_t>(
                          std::ranges::count(std::string_view(program).substr(0, mark), '\n'))};
}

} // namespace slang::fuzz
