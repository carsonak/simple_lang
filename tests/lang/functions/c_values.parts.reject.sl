//@ rule: fun.c_values
@[layout(C)] struct Named { name: String; }
extern "C" fun text(s: String); //~ S0067
extern "C" fun named(s: Named); //~ S0067
extern "C" fun nothing(u: ()); //~ S0067
fun main() {}
