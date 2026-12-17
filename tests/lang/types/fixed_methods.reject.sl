//@ rule: method.fixed
struct D1 { x: i64; fun drop(self: Self) {} } //~ S0055
struct D2 { x: i64; fun drop(self: *Self) {} } //~ S0055
struct D3 { x: i64; fun drop(self: *mut Self, n: i64) {} } //~ S0055
struct D4 { x: i64; fun drop(self: *mut Self) -> i64 { return 1; } } //~ S0055
struct D5 { x: i64; fun drop() {} } //~ S0055
struct D6 { x: i64; fun drop![T](self: *mut Self) {} } //~ S0055
struct F1 { x: i64; fun fmt(self: Self, buf: *mut FmtBuf) {} } //~ S0055
struct F2 { x: i64; fun fmt(self: *Self) {} } //~ S0055
struct F3 { x: i64; fun fmt(self: *Self, buf: i64) {} } //~ S0055
struct F4 { x: i64; fun fmt(self: *Self, buf: *FmtBuf) {} } //~ S0055
// It would change a 'const' that is only printed.
struct F5 { x: i64; fun fmt(self: *mut Self, buf: *mut FmtBuf) { self.x = 2; } } //~ S0055
struct F6 { x: i64; fun fmt(self: *Self, buf: *mut FmtBuf) -> i64 { return 1; } } //~ S0055
struct F7 { x: i64; fun fmt![T](self: *Self, buf: *mut FmtBuf) {} } //~ S0055
struct R1 { x: i64; fun repr(self: *Self) -> String { return String("a"); } } //~ S0055
enum E { A, fun fmt(self: Self, buf: *mut FmtBuf) {} } //~ S0055
fun main() {}
