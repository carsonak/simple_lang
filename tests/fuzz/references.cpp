/// @file
/// @brief The generator of programs about references.
///
/// What it can write stands in two tables: how to get a value of each kind, and what to do with it.
/// A phase that adds a type with references adds it there.

#include "references.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <span>
#include <string_view>
#include <vector>

namespace slang::fuzz {

namespace {

/// Types and functions that every program has. A `Num` that is gone holds -999, so a program that
/// prints that number has read a dead one. A `Note` reads the text it refers to when it ends.
///
/// A map never has more than the one key "key" between two statements, because a loop over a map
/// goes in another order in each run. `stir` makes it grow.
constexpr std::string_view kPrelude = R"(import std.core;
import std.collections;
import std.sync;
struct Num { n: i64; fun drop(self: *mut Self) { self.n = -999; } fun get(self: *Self) -> *i64 { return self.n.&; } }
struct View { s: str; fun get(self: *Self) -> str { return self.s; } }
struct Hold { to: *mut collections.Vec![str]; seen: str; fun add(self: *mut Self, s: str) { self.to.push(s); } }
struct Both { text: String; more: Option![String]; }
struct Note { text: str; fun drop(self: *mut Self) { println(f"end of {self.text}"); } }
fun view_of(s: *String) -> View { return View.{ s: s[..] }; }
fun first(all: *collections.Vec![str]) -> str { return match all.get(0) { Option.Some(s) => s.*, Option.None => "none" }; }
fun first_text(all: *collections.Vec![String]) -> str { return match all.get(0) { Option.Some(s) => s[..], Option.None => "none" }; }
fun longer(a: str, b: str) -> str { if a.len() > b.len() { return a; } return b; }
fun name_of(o: *Option![String]) -> str { return match o.* { Option.Some(s) => s[..], Option.None => "nobody" }; }
fun list(a: str, b: str) -> collections.Vec![str] { var v = collections.Vec![str](); v.push(a); v.push(b); return v; }
fun keep(all: *mut collections.Vec![str], s: str) -> str { all.push(s); return first(all as *collections.Vec![str]); }
interface Named { fun name(self: *Self) -> str; fun put(self: *mut Self, s: str); }
fun Both.name(self: *Self) -> str { return self.text as str; }
fun Both.put(self: *mut Self, s: str) { self.text.push_str(s); }
fun View.name(self: *Self) -> str { return self.s; }
fun View.put(self: *mut Self, s: str) { self.s = s; }
fun called(a: *Named, b: str) -> str { if a.name().len() > 3 { return a.name(); } return b; }
fun put_made(a: *mut Named) { const s = f"put {a.name().len()}"; a.put(s as str); }
fun stir(m: *mut collections.HashMap![String, String]) {
    for i <- 0..20 { _ = m.insert(f"more {i}", f"value {i}"); }
    for i <- 0..20 { println(m.remove(f"more {i}" as str).is_some()); }
}
fun link(c: *core.Cell![str], s: str) { c.set(s); }
fun hold(into: *mut str, s: str) -> bool { into.* = s; return true; }
)";

/// @brief Values of one kind, and how to write them.
///
/// In a text, `{v:kind}` is a variable in reach, `{$}` the one named last, `{e:kind}` any value,
/// `{#}` a new number, and `{x}` the name that a block brings.
struct Kind {
  std::string_view name;
  std::string_view type;
  std::span<const std::string_view> values; ///< The first needs no variable,
                                            ///< if there is such a way.
};

constexpr std::array<std::string_view, 3> kNum{"Num.{ n: {#} }", "move {v:num}",
                                               "Num.{ n: {e:pnum}.n }"};
constexpr std::array<std::string_view, 14> kText{
    "String(cap: {#})",
    "f\"made {{e:str}:*^12} {#}\"",
    "f\"{{v:text}}{{e:str}}\"",
    "String(\"text {#}\")",
    "String({e:str})",
    "move {v:text}",
    "move {v:text}",
    "{v:texts}.pop().unwrap_or(String(\"empty {#}\"))",
    "{v:opt}.take().unwrap_or({e:text})",
    "{v:both}.more.take().unwrap_or(String(\"no more {#}\"))",
    "{v:map}.remove({e:str}).unwrap_or({e:text})",
    "{v:deque}.pop_front().unwrap_or(String(\"nothing {#}\"))",
    "{v:mboth}.more.take().unwrap_or({e:text})",
    "{v:mtexts}.pop().unwrap_or({e:text})"};
constexpr std::array<std::string_view, 45> kStr{
    "\"word {#}\"",
    "{v:text}[..]",
    "{v:text}[..]",
    "{v:text}[..][0..2]",
    "{v:ptext}[..]",
    "{v:mtext}[..]",
    "{v:view}.get()",
    "{v:view}.s",
    "{e:view}.get()",
    "{v:cell}.get()",
    "{v:rc}.get()",
    "first({v:strs}.&)",
    "{v:strs}.pop().unwrap_or(\"gone\")",
    "first_text({v:texts}.&)",
    "longer({e:str}, {e:str})",
    "name_of({v:opt}.&)",
    "{v:pair}.0",
    "{v:fstr}()",
    "{e:fstr}()",
    "{v:str}",
    "{v:str}",
    "{v:mutex}.lock().*",
    "first({v:refcell}.borrow().*.&)",
    "{v:guard}[..][0]",
    "keep({v:strs}.&mut, {e:str})",
    "{v:array}[1][..]",
    "{v:both}.text[..]",
    "{v:map}[\"key\"][..]",
    "{v:deque}[0][..]",
    "{v:strs}[0]",
    "{v:guard}[0]",
    "if {e:str} < {e:str} { yield {e:str}; } else { yield {e:str}; }",
    "{v:onamed}.name()",
    "{v:pnamed}.name()",
    "called({e:pnamed}, {e:str})",
    "{v:text} as str",
    "{v:text}[..]",
    "{v:mtext}.* as str",
    "{v:box}.* as str",
    "f\"made {{e:str}}\" as str",
    "{v:parts}[0]",
    "{v:note}.text",
    "{v:notes}[0].text",
    "{v:mboth}.text[..]",
    "{v:mtexts}[0][..]"};
constexpr std::array<std::string_view, 12> kTextPointer{
    "{v:text}.&",           "{v:ptext}",      "{v:box}.*.&",      "{v:texts}[..][0].&",
    "{v:mtext} as *String", "{v:array}[0].&", "{v:both}.text.&",  "{v:texts}[0].&",
    "{v:map}[\"key\"].&",   "{v:deque}[0].&", "{v:mboth}.text.&", "{v:mtexts}[0].&"};
constexpr std::array<std::string_view, 11> kTextMut{
    "{v:text}.&mut",     "{v:text}.&mut",       "{v:mtext}",         "{v:box}.*.&mut",
    "{v:array}[0].&mut", "{v:both}.text.&mut",  "{v:texts}[0].&mut", "{v:map}[\"key\"].&mut",
    "{v:deque}[0].&mut", "{v:mboth}.text.&mut", "{v:mtexts}[0].&mut"};
constexpr std::array<std::string_view, 3> kView{"View.{ s: {e:str} }", "view_of({e:ptext})",
                                                "{v:view}"};
constexpr std::array<std::string_view, 5> kStrs{"collections.Vec![str]()", "list({e:str}, {e:str})",
                                                "move {v:strs}", "list({e:str}, \"second\")",
                                                "collections.Vec.from([{e:str}, {e:str}])"};
constexpr std::array<std::string_view, 3> kTexts{"collections.Vec![String]()", "move {v:texts}",
                                                 "collections.Vec.from([{e:text}, {e:text}])"};
constexpr std::array<std::string_view, 4> kOption{"Option![String].Some(String(\"some {#}\"))",
                                                  "Option![String].Some({e:text})", "move {v:opt}",
                                                  "{v:opt}.take()"};
constexpr std::array<std::string_view, 1> kCell{"core.Cell({e:str})"};
constexpr std::array<std::string_view, 2> kRc{"core.Rc(core.Cell({e:str}))", "{v:rc}.dup()"};
constexpr std::array<std::string_view, 1> kRefCell{"core.RefCell({e:strs})"};
constexpr std::array<std::string_view, 1> kGuard{"{v:refcell}.borrow_mut()"};
constexpr std::array<std::string_view, 1> kMutex{"sync.Mutex({e:str})"};
constexpr std::array<std::string_view, 2> kBox{"core.Owned({e:text})", "move {v:box}"};
constexpr std::array<std::string_view, 8> kStrFunction{
    "fun() -> str { return \"made {#}\"; }",
    "fun[{v:text}.&]() -> str { return {$}[..]; }",
    "fun[move {v:strs}]() -> str { return {$}[..][0]; }",
    "fun[{v:str}]() -> str { return {$}; }",
    "fun[{v:strs}.&mut]() -> str { {$}.push(\"pushed\"); return first({$} as "
    "*collections.Vec![str]); }",
    "fun[{v:text}.&mut]() -> str { {$}.push_str(\"+\"); return {$}[..]; }",
    "fun[{v:fstr}]() -> str { return {$}(); }",
    "{v:fstr}"};
constexpr std::array<std::string_view, 9> kAction{
    "fun(x: str) { println(x); }",
    "fun[{v:strs}.&mut](x: str) { {$}.push(\"pushed\"); println(x); }",
    "fun[{v:text}.&mut](x: str) { {$}.push_str(x); }",
    "fun[{v:cell}.&](x: str) { println({$}.get()); {$}.set(\"set\"); println(x); }",
    "fun[move {v:rc}](x: str) { println({$}.get()); println(x); }",
    "fun[move {v:cell}](x: str) { println({$}.get()); {$}.set(\"after\"); }",
    "fun[move {v:text}](x: str) { println(x); println({$}[..]); }",
    "fun[{v:action}](x: str) { {$}(x); }",
    "{v:action}"};
constexpr std::array<std::string_view, 3> kPair{"({e:str}, {#})", "{v:pair}", "({v:pair}.0, {#})"};
constexpr std::array<std::string_view, 1> kArray{"[{e:text}, {e:text}]"};
constexpr std::array<std::string_view, 2> kBoth{"Both.{ text: {e:text}, more: {e:opt} }",
                                                "move {v:both}"};
constexpr std::array<std::string_view, 2> kNote{"Note.{ text: {e:str} }", "move {v:note}"};
constexpr std::array<std::string_view, 3> kNotes{"collections.Vec![Note]()", "move {v:notes}",
                                                 "collections.Vec.from([{e:note}, {e:note}])"};
constexpr std::array<std::string_view, 2> kBothMut{"{v:both}.&mut", "{v:mboth}"};
constexpr std::array<std::string_view, 2> kTextsMut{"{v:texts}.&mut", "{v:mtexts}"};
constexpr std::array<std::string_view, 3> kNumPointer{"{v:num}.&", "{v:pnum}", "{v:mnum} as *Num"};
constexpr std::array<std::string_view, 2> kNumMut{"{v:num}.&mut", "{v:mnum}"};
constexpr std::array<std::string_view, 3> kInt{"{v:num}.n.&", "{e:pnum}.get()", "{v:pint}"};
constexpr std::array<std::string_view, 2> kHold{"Hold.{ to: {v:strs}.&mut, seen: {e:str} }",
                                                "move {v:hold}"};

constexpr std::array<std::string_view, 3> kMap{
    "collections.HashMap.from([(String(\"key\"), {e:text})])", "move {v:map}",
    "region { yield collections.HashMap.from([(String(\"key\"), {e:text})]); }"};
constexpr std::array<std::string_view, 2> kDeque{"collections.Deque.from([{e:text}, {e:text}])",
                                                 "move {v:deque}"};

constexpr std::array<std::string_view, 5> kNamed{"{v:both}.& as *Named", "{v:view}.& as *Named",
                                                 "{v:mnamed} as *Named", "{v:onamed}.*.&",
                                                 "{v:pnamed}"};
constexpr std::array<std::string_view, 4> kNamedMut{"{v:both}.&mut as *mut Named",
                                                    "{v:view}.&mut as *mut Named",
                                                    "{v:onamed}.*.&mut", "{v:mnamed}"};
constexpr std::array<std::string_view, 3> kNamedOwned{
    "core.Owned({e:both}) as core.Owned![Named]", "move {v:onamed}",
    "region { yield core.Owned({e:both}) as core.Owned![Named]; }"};

constexpr std::array<std::string_view, 5> kParts{
    "{v:strs} as []str", "{v:strs}[..]", "[{e:str}, {e:str}]", "{v:parts}[..]", "{v:guard}[..]"};

/// Every kind. Those without a way that needs no variable come last.
constexpr std::array kKinds{
    Kind{"text", "String", kText},
    Kind{"str", "str", kStr},
    Kind{"num", "Num", kNum},
    Kind{"strs", "collections.Vec![str]", kStrs},
    Kind{"texts", "collections.Vec![String]", kTexts},
    Kind{"opt", "Option![String]", kOption},
    Kind{"view", "View", kView},
    Kind{"cell", "core.Cell![str]", kCell},
    Kind{"rc", "core.Rc![core.Cell![str]]", kRc},
    Kind{"refcell", "core.RefCell![collections.Vec![str]]", kRefCell},
    Kind{"mutex", "sync.Mutex![str]", kMutex},
    Kind{"box", "core.Owned![String]", kBox},
    Kind{"fstr", "fun() -> str", kStrFunction},
    Kind{"action", "fun(str) -> ()", kAction},
    Kind{"pair", "(str, i64)", kPair},
    Kind{"array", "[2]String", kArray},
    Kind{"both", "Both", kBoth},
    Kind{"note", "Note", kNote},
    Kind{"notes", "collections.Vec![Note]", kNotes},
    Kind{"map", "collections.HashMap![String, String]", kMap},
    Kind{"deque", "collections.Deque![String]", kDeque},
    Kind{"onamed", "core.Owned![Named]", kNamedOwned},
    Kind{"parts", "[]str", kParts},
    Kind{"pnamed", "*Named", kNamed},
    Kind{"mnamed", "*mut Named", kNamedMut},
    Kind{"ptext", "*String", kTextPointer},
    Kind{"mtext", "*mut String", kTextMut},
    Kind{"mboth", "*mut Both", kBothMut},
    Kind{"mtexts", "*mut collections.Vec![String]", kTextsMut},
    Kind{"pnum", "*Num", kNumPointer},
    Kind{"mnum", "*mut Num", kNumMut},
    Kind{"pint", "*i64", kInt},
    Kind{"hold", "Hold", kHold},
    Kind{"guard", "core.RefMut![collections.Vec![str]]", kGuard},
};

/// Statements.
constexpr std::array<std::string_view, 106> kActions{
    "println({v:text}[0]);",
    "for i, c <- {v:str} { println(f\"{i}{c}\"); }",
    "println(f\"{{e:str}:>30}|{{v:text}:<9s}|{{v:str}:r}\");",
    "{v:text}.push_char('é');",
    "{v:text}.push_str(f\"{{v:text}}\"[..]);",
    "{v:text}.reserve({#});",
    "{v:mtext}.push_char('x');",
    "println({e:str});",
    "println({v:str});",
    "println({v:str});",
    "{v:text}.push_str({e:str});",
    "{v:text}.push_str(\" and more of it, so that it has to grow\");",
    "{v:text}.clear();",
    "{v:text} = {e:text};",
    "{v:str} = {e:str};",
    "{v:str} = {e:str};",
    "{v:strs}.push({e:str});",
    "{v:strs}.clear();",
    "{v:strs} = {e:strs};",
    "{v:texts}.push({e:text});",
    "{v:texts}.clear();",
    "_ = {v:texts}.pop();",
    "{v:texts}[0] = {e:text};",
    "{v:opt} = {e:opt};",
    "{v:opt} = Option.None;",
    "println(name_of({v:opt}.&));",
    "{v:cell}.set({e:str});",
    "println({v:cell}.get());",
    "link({v:cell}.&, {e:str});",
    "{v:rc}.set({e:str});",
    "link({v:rc}.*.&, {e:str});",
    "println({v:rc}.get());",
    "{v:refcell}.borrow_mut().push({e:str});",
    "println(first({v:refcell}.borrow().*.&));",
    "{v:guard}.push({e:str});",
    "{v:mutex}.lock().* = {e:str};",
    "println({v:mutex}.lock().*);",
    "{v:mtext}.push_str({e:str});",
    "{v:mtext}.* = {e:text};",
    "{v:mtext} = {e:mtext};",
    "println({v:ptext}[..]);",
    "{v:ptext} = {e:ptext};",
    "{v:box}.* = {e:text};",
    "{v:box} = {e:box};",
    "{v:view} = {e:view};",
    "println({v:view}.get());",
    "{v:action}({e:str});",
    "{v:action} = {e:action};",
    "println({v:fstr}());",
    "{v:fstr} = {e:fstr};",
    "{v:pair}.0 = {e:str};",
    "{v:array}[{#} % 2] = {e:text};",
    "{v:both}.text = {e:text};",
    "{v:both}.more = {e:opt};",
    "{v:hold}.add({e:str});",
    "println({v:hold}.seen);",
    "{v:num} = {e:num};",
    "{v:mnum}.n += 1;",
    "{v:pnum} = {e:pnum};",
    "{v:pint} = {e:pint};",
    "println(f\"{{v:pnum}.n}\");",
    "println(f\"{{v:pint}.*}\");",
    "stir({v:map}.&mut);",
    "_ = {v:map}.insert(String(\"key\"), {e:text});",
    "{v:map}[\"key\"] = {e:text};",
    "_ = {v:map}.remove(\"key\");",
    "{v:map} = {e:map};",
    "{v:deque}.push_back({e:text});",
    "{v:deque}.push_front({e:text});",
    "{v:deque}[0] = {e:text};",
    "_ = {v:deque}.pop_back();",
    "{v:strs}[0] = {e:str};",
    "{v:texts}[0].push_str({e:str});",
    "println({v:text} == {e:text});",
    "println({v:texts} < {e:texts});",
    "collections.sort({v:texts}[..]);",
    "collections.sort({v:strs}[..]);",
    "for s <- move {v:texts} { println(s); }",
    "for s <- move {v:deque} { println(s); }",
    "for k, t <- move {v:map} { println(t); }",
    "{v:onamed}.put({e:str});",
    "{v:mnamed}.put({e:str});",
    "put_made({e:mnamed});",
    "println({v:pnamed}.name());",
    "{v:onamed} = {e:onamed};",
    "{v:pnamed} = {e:pnamed};",
    "{v:parts} = {e:parts};",
    "println({v:parts});",
    "{v:note}.text = {e:str};",
    "{v:note} = {e:note};",
    "drop(move {v:note});",
    "{v:notes}.push({e:note});",
    "{v:notes}.clear();",
    "_ = {v:notes}.pop();",
    "{v:mboth}.text.push_str({e:str});",
    "{v:mboth}.text = {e:text};",
    "{v:mboth}.more = {e:opt};",
    "{v:mboth}.* = {e:both};",
    "{v:mtexts}.push({e:text});",
    "{v:mtexts}.clear();",
    "{v:mtexts}[0].push_str({e:str});",
    "{v:mtexts}.* = {e:texts};",
    ":out for { for { {v:str} = {e:str}; break :out; } finally { {v:text} = {e:text}; } }",
    ":out for i{#} <- 0..2 { for { {v:str} = {e:str}; continue :out; } finally { "
    "{v:text}.push_str(\" and more of it, so that it has to grow\"); } }",
    "if hold({v:str}.&mut, {e:str}) { println({v:str}); }",
    "for hold({v:str}.&mut, {e:str}) { println({v:str}); break; }"};

/// What `main` does last with each variable that the compiler still allows.
constexpr std::array<std::string_view, 29> kUses{
    "println({v:str});",
    "println({v:text}[..]);",
    "println({v:ptext}[..]);",
    "println({v:mtext}[..]);",
    "println({v:view}.get());",
    "println({v:cell}.get());",
    "println({v:rc}.get());",
    "println({v:pair}.0);",
    "println({v:mutex}.lock().*);",
    "println({v:box}[..]);",
    "println({v:fstr}());",
    "{v:action}(\"last\");",
    "println(name_of({v:opt}.&));",
    "println(f\"{{v:pnum}.n}\");",
    "println(f\"{{v:mnum}.n}\");",
    "println(f\"{{v:pint}.*}\");",
    "for s <- {v:strs}[..] { println(s); }",
    "for s <- {v:texts}[..] { println(s[..]); }",
    "for s <- {v:refcell}.borrow()[..] { println(s); }",
    "for s <- {v:deque} { println(s); }",
    "for k, t <- {v:map} { println(t); }",
    "println({v:onamed}.name());",
    "println({v:pnamed}.name());",
    "println({v:mnamed}.name());",
    "for s <- {v:parts} { println(s); }",
    "println({v:note}.text);",
    "for n <- {v:notes} { println(n.text); }",
    "println({v:mboth}.text);",
    "for s <- {v:mtexts}[..] { println(s); }"};

/// @brief Start of a block, with a name of some kind that holds in it.
struct Head {
  std::string_view text; ///< How it starts.
  std::string_view kind; ///< Its kind, or empty.
  std::string_view end;  ///< What ends the block.
};

constexpr std::array kHeads{
    Head{"{", "", "}"},
    Head{"for i{#} <- 0..2 {", "", "}"},
    Head{"if {v:str}.len() > 6 {", "", "}"},
    Head{"region {", "", "}"},
    Head{"for c{#} <- {v:text} {", "", "}"},
    Head{"match {v:opt} { Option.None => {}, Option.Some({x}) => {", "text", "} }"},
    Head{"match {v:both}.more { Option.None => {}, Option.Some({x}) => {", "text", "} }"},
    Head{"match {v:mboth}.more { Option.None => {}, Option.Some({x}) => {", "text", "} }"},
    Head{"for {x} <- {v:mtexts}[..] {", "text", "}"},
    Head{"match {e:opt} { Option.None => {}, Option.Some({x}) => {", "text", "} }"},
    Head{"for {x} <- {v:array} {", "text", "}"},
    Head{"for {x} <- {v:strs}[..] {", "str", "}"},
    Head{"for {x} <- {v:texts}[..] {", "text", "}"},
    Head{"for {x} <- {v:strs} {", "str", "}"},
    Head{"for {x} <- {v:deque} {", "text", "}"},
    Head{"for k{#}, {x} <- {v:map} {", "text", "}"},
    Head{"for {x} <- move {v:texts} {", "text", "}"},
    Head{"for {x} <- move {v:array} {", "text", "}"},
    Head{"for {x} <- move {v:deque} {", "text", "}"},
    Head{"for k{#}, {x} <- move {v:map} {", "text", "}"},
};

/// @brief Writes one program.
class ReferenceWriter {
public:
  ReferenceWriter(Choices& choices, const Accepts& accepts, Tally& tally)
      : choices_(choices), accepts_(accepts), tally_(tally) {}

  std::string run();

private:
  struct Variable {
    std::string name;
    std::size_t kind = 0;
  };

  struct Function {
    std::string name;
    std::vector<std::size_t> params;
    std::size_t result = 0;
  };

  static std::size_t kind_named(std::string_view name) {
    return static_cast<std::size_t>(std::ranges::find(kKinds, name, &Kind::name) - kKinds.begin());
  }

  template <typename Range> auto& pick(Range& range) {
    return range[choices_.below(static_cast<std::uint32_t>(range.size()))];
  }

  /// @brief Returns what completes the program after the lines so far.
  std::string closers() const {
    std::string out;
    for (std::size_t i = ends_.size(); i > 0; --i)
      out += ends_[i - 1];
    return out;
  }

  /// @brief Adds a line if the compiler accepts the program with it.
  bool keep(const std::string& line) {
    // Locking a Mutex twice in one statement waits forever.
    const std::size_t lock = line.find(".lock()");
    if (line.empty() ||
        (lock != std::string::npos && line.find(".lock()", lock + 1) != std::string::npos))
      return false;
    const std::size_t size = source_.size();
    source_ += line + "\n";
    if (accepts_(source_ + closers())) {
      for (const std::string_view row : rows_)
        ++tally_[row];
      return true;
    }
    source_.resize(size);
    return false;
  }

  /// @brief Fills in a text of the tables.
  /// @return Empty when it needs a variable and there is none.
  std::string fill(std::string_view text, unsigned depth) {
    std::string out;
    std::string last;
    while (!text.empty()) {
      if (text.starts_with("{$}")) {
        out += last;
        text.remove_prefix(3);
      } else if (text.starts_with("{#}")) {
        out += std::to_string(++numbers_);
        text.remove_prefix(3);
      } else if (text.starts_with("{x}")) {
        out += block_name_;
        text.remove_prefix(3);
      } else if (text.starts_with("{v:") || text.starts_with("{e:")) {
        const bool is_variable = text[1] == 'v';
        const std::size_t end = text.find('}');
        const std::size_t kind = kind_named(text.substr(3, end - 3));
        const std::string part = is_variable ? variable(kind) : value(kind, depth + 1);
        if (part.empty())
          return {};
        if (is_variable)
          last = part;
        out += part;
        text.remove_prefix(end + 1);
      } else {
        out += text.front();
        text.remove_prefix(1);
      }
    }
    return out;
  }

  std::string variable(std::size_t kind) {
    if (!only_.empty())
      return only_;
    std::vector<const Variable*> found;
    for (const Variable& v : variables_) {
      if (v.kind == kind)
        found.push_back(&v);
    }
    return found.empty() ? std::string{} : pick(found)->name;
  }

  /// @brief Writes a value of a kind.
  /// @return Empty when there is no way.
  std::string value(std::size_t kind, unsigned depth) {
    const auto& ways = kKinds[kind].values;
    if (depth < 3) {
      for (int attempt = 0; attempt < 4; ++attempt) {
        const std::size_t known = rows_.size();
        std::string made;
        if (choices_.chance(20)) {
          made = call(kind, depth);
        } else {
          const std::string_view way = pick(ways);
          rows_.push_back(way);
          made = fill(way, depth);
        }
        if (!made.empty())
          return made;
        rows_.resize(known);
      }
    }
    return depth < 6 ? fill(ways.front(), depth) : std::string{};
  }

  /// @brief Calls a function written before.
  std::string call(std::size_t result, unsigned depth) {
    std::vector<const Function*> fitting;
    for (const Function& f : functions_) {
      if (f.result == result)
        fitting.push_back(&f);
    }
    if (fitting.empty())
      return {};
    const Function& f = *pick(fitting);
    std::string args;
    for (const std::size_t param : f.params) {
      const std::string arg = value(param, depth + 1);
      if (arg.empty())
        return {};
      args += (args.empty() ? "" : ", ") + arg;
    }
    return f.name + "(" + args + ")";
  }

  bool declare(std::size_t kind) {
    rows_.clear();
    const std::string init = value(kind, 0);
    if (init.empty())
      return false;
    const std::string name = std::format("v{}", ++numbers_);
    if (!keep(std::format("var {}: {} = {};", name, kKinds[kind].type, init)))
      return false;
    variables_.push_back({name, kind});
    return true;
  }

  void statements(std::uint32_t count) {
    for (; count > 0 && !choices_.empty(); --count) {
      const std::uint32_t what = choices_.below(10);
      if (what < 3)
        declare(choices_.below(static_cast<std::uint32_t>(kKinds.size())));
      else if (what < 4 && ends_.size() < 5)
        block();
      else
        act();
    }
  }

  void act() {
    const std::string_view action = pick(kActions);
    rows_ = {action};
    keep(fill(action, 0));
  }

  void block() {
    const Head& head = pick(kHeads);
    const std::string name = std::format("x{}", ++numbers_);
    block_name_ = name;
    const std::size_t size = source_.size();
    const std::size_t known = variables_.size();
    ends_.push_back(std::string(head.end) + "\n");
    rows_ = {head.text};
    if (!keep(fill(head.text, 0))) {
      ends_.pop_back();
      return;
    }
    if (!head.kind.empty())
      variables_.push_back({name, kind_named(head.kind)});
    statements(1 + choices_.below(6));
    variables_.resize(known);
    source_ += ends_.back();
    ends_.pop_back();
    // Cannot happen: the same text was accepted with the end behind it.
    if (!accepts_(source_ + closers()))
      source_.resize(size);
  }

  void function();

  Choices& choices_;
  const Accepts& accepts_;
  Tally& tally_;
  std::vector<std::string_view> rows_; ///< Table entries in the line being made.
  std::string only_;                   ///< Variable for every `{v:...}`, if set.
  std::string block_name_;             ///< What `{x}` stands for.
  std::string source_;                 ///< Accepted lines.
  std::vector<std::string> ends_;      ///< Ends of the open blocks, outermost first.
  std::vector<Variable> variables_;
  std::vector<Function> functions_;
  unsigned numbers_ = 0;
};

std::string ReferenceWriter::run() {
  source_ = kPrelude;
  for (std::uint32_t i = choices_.below(4); i > 0; --i)
    function();
  variables_.clear();
  source_ += "fun main() {\n";
  ends_ = {"}\n"};
  // Most of what follows needs something to refer to.
  for (const std::string_view kind : {"text", "str", "strs", "num"})
    declare(kind_named(kind));
  statements(20 + choices_.below(50));
  // A reference that is used once more must still be valid.
  for (const Variable& v : std::vector(variables_)) {
    for (const std::string_view use : kUses) {
      if (use.contains("{v:" + std::string(kKinds[v.kind].name) + "}")) {
        rows_ = {use};
        only_ = v.name;
        keep(fill(use, 0));
      }
    }
  }
  return source_ + closers();
}

void ReferenceWriter::function() {
  Function f{.name = std::format("f{}", ++numbers_), .params = {}, .result = 0};
  variables_.clear();
  std::string params;
  for (std::uint32_t i = 1 + choices_.below(3); i > 0; --i) {
    const auto kind = choices_.below(static_cast<std::uint32_t>(kKinds.size()));
    const std::string name = std::format("p{}", ++numbers_);
    f.params.push_back(kind);
    variables_.push_back({name, kind});
    params += std::format("{}{}: {}", params.empty() ? "" : ", ", name, kKinds[kind].type);
  }
  f.result = choices_.below(static_cast<std::uint32_t>(kKinds.size()));
  ends_ = {"panic(\"no result\");\n}\n"};
  rows_.clear();
  const std::size_t size = source_.size();
  if (!keep(std::format("fun {}({}) -> {} {{", f.name, params, kKinds[f.result].type)))
    return;
  statements(choices_.below(8));
  ends_ = {"}\n"};
  for (int attempt = 0; attempt < 8; ++attempt) {
    rows_.clear();
    const std::string result = value(f.result, 0);
    if (!result.empty() && keep(std::format("return {};", result))) {
      source_ += closers();
      ends_.clear();
      functions_.push_back(std::move(f));
      return;
    }
  }
  source_.resize(size);
  ends_.clear();
}

} // namespace

std::string generate_references(Choices& choices, const Accepts& accepts, Tally& tally) {
  return ReferenceWriter(choices, accepts, tally).run();
}

Tally empty_tally() {
  Tally tally;
  for (const Kind& kind : kKinds) {
    for (const std::string_view way : kind.values)
      tally[way] = 0;
  }
  for (const std::string_view action : kActions)
    tally[action] = 0;
  for (const std::string_view use : kUses)
    tally[use] = 0;
  for (const Head& head : kHeads)
    tally[head.text] = 0;
  return tally;
}

} // namespace slang::fuzz
