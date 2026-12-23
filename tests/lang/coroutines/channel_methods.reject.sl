//@ rule: chan.close
//@ rule: chan.try
//@ rule: chan.select
fun f(c: Chan![i64], functions: Chan![fun() -> i64]) {
    c.end();                //~ S0030
    c.close(1);             //~ S0016
    _ = c.try_send();       //~ S0016
    _ = c.try_send("text"); //~ S0010
    select { v <- c { } }   //~ S0006
    select { const g, ok <- functions { _ = ok; _ = g(); } } //~ S0020
}
