//@ rule: warn.unreachable
//@ flags: --deny-warnings
fun f(n: i64) -> i64 {
    for i <- 0..n {
        if i == 2 {
            break;
            println("after break"); //~ W0003
        }
        continue;
        println(i); //~ W0003
    }
    if n < 0 {
        panic("negative");
        return 0; //~ W0003
    }
    if n == 99 {
        for {
            println(n);
        }
        println("after infinite loop"); //~ W0003
    }
    if n == 98 {
        for {
            for _ <- 0..2 {
                break;
            }
        }
        println("inner break does not exit outer loop"); //~ W0003
    }
    return n;
    println("after return"); //~ W0003
}
fun main() { println(f(3)); }
