//@ rule: fun.closure
//@ rule: fun.environment
// Functions that take their arguments one after the other. Keeping such a
// function in a name and calling it later is in closure.run.sl.
fun add(a: i64) -> fun(i64) -> i64 {
    return fun[a](b: i64) -> i64 { return a + b; };
}

fun add3(a: i64) -> fun(i64) -> fun(i64) -> i64 {
    return fun[a](b: i64) -> fun(i64) -> i64 {
        return fun[a, b](c: i64) -> i64 { return a + b + c; };
    };
}

fun greet(greeting: String) -> fun(str) -> String {
    return fun[move greeting](name: str) -> String {
        return f"{greeting}, {name}";
    };
}

fun main() {
    println(f"{add(2)(3)}");
    println(f"{add3(1)(2)(3)}");

    // The inner functions of one outer one are apart as well.
    const one = add3(1);
    const small = one(2);
    const large = one(20);
    println(f"{small(3)} {large(3)} {small(4)}");

    const two = add(2);
    const ten = add(10);
    println(f"{two(1)} {ten(1)} {two(5)} {ten(5)}");

    const hello = greet(String("Hello"));
    const first = hello("Ada");
    println(hello("Alan"));
    println(first);
}
