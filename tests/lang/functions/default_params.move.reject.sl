//@ rule: fun.defaults_params
fun moves(s: String, t: String = move s) {}                              //~ S0024
fun copies(s: String, t: String = s) {}                                  //~ S0024
