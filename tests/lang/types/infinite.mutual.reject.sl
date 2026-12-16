//@ rule: type.size
struct A { b: B; } //~ S0021
enum B { Empty, Full(A) }
