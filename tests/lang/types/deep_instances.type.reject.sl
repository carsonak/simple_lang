//@ rule: type.size
struct Node![T] { value: T; next: Option![*Node![Node![T]]]; } //~ S0021
fun main() { const a = Node![i64].{ value: 3, next: Option.None }; println(a.value); }
