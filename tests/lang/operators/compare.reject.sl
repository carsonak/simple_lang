//@ rule: op.compare
struct Plain {
    x: i64;
}

struct Work {
    f: fun() -> i64;
}

@[derive(Ord)] //~ S0052
struct Measure {
    value: f64;
}

@[derive(Ord)] //~ S0052
enum Choice {
    One(Plain),
}

@[derive(Eq)] //~ S0052
struct Same {
    x: i64;
}

@[cell] //~ S0052
enum Wrong {
    A,
}

struct Raw {
    p: RawPtr;
}

struct Pair![A, B] {
    a: A;
    b: B;
}

op Pair![A: Ord, B].<=>(self: *Self, other: *Self) -> Ordering {
    return self.a <=> other.a;
}

fun largest![T: Ord](a: *T, b: *T) -> bool { return a.* < b.*; }
fun same![T](a: *T, b: *T) -> bool { return a.* == b.*; } //~ S0028

fun test(a: *Plain, w: *Work, r: *Raw, p: *Pair![Plain, i64]) {
    _ = a.* < a.*; //~ S0028
    _ = a.* <=> a.*; //~ S0028
    _ = w.* == w.*; //~ S0028
    _ = r.* == r.*; //~ S0028
    _ = p.* < p.*; //~ S0028
    _ = 1.5 <=> 2.5; //~ S0028
    _ = 1 <=> "a"; //~ S0028
    _ = largest(a, a); //~ S0008
    _ = largest(1.5.&, 2.5.&); //~ S0008
    _ = [w.*] == [w.*]; //~ S0024 S0024 S0028
}

fun main() {}
