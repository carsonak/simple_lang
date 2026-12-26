//@ rule: generic.interface
// Calling generic methods of interfaces through type-parameter bounds: explicit and inferred
// arguments, receiver and static calls, `cor`, compound types, interface+method generics, and
// propagated `Zero` needs.

interface Marker![A] {
    fun tag(self: *Self) -> A;
}

interface Maker {
    fun make![T: Zero](self: *Self) -> T;
    fun echo![T](self: *Self, x: T) -> T;
    fun wrap_opt![T](self: *Self, x: T) -> Option![T];
    fun first![T: Copy](self: *Self, xs: []T) -> T;
    fun spawn_echo![T](self: *Self, x: T) -> Task![T];
    fun make_chan![T](self: *Self) -> Chan![T];
    fun apply![T](self: *Self, f: fun(T) -> T, x: T) -> T;
    fun lift![T](self: *Self, x: T) -> Union![T, bool];
    fun make_static![T: Zero]() -> T;
    fun echo_static![T](x: T) -> T;
}

interface Boxed![A] {
    fun pair![T](self: *Self, x: T) -> (A, T);
    fun check![T: Marker![A]](self: *Self, x: *T) -> A;
    fun check_self![T: Marker![Self]](self: *Self, x: *T) -> Self;
}

struct Impl {
    base: i64;
    fun make![T: Zero](self: *Self) -> T { return T(); }
    fun echo![T](self: *Self, x: T) -> T { return move x; }
    fun wrap_opt![T](self: *Self, x: T) -> Option![T] { return Option![T].Some(move x); }
    fun first![T: Copy](self: *Self, xs: []T) -> T { return xs[0]; }
    fun spawn_echo![T](self: *Self, x: T) -> Task![T] {
        return cor identity(move x);
    }
    fun make_chan![T](self: *Self) -> Chan![T] { return Chan![T](cap: 1); }
    fun apply![T](self: *Self, f: fun(T) -> T, x: T) -> T { return f(move x); }
    fun lift![T](self: *Self, x: T) -> Union![T, bool] { return move x; }
    fun make_static![T: Zero]() -> T { return T(); }
    fun echo_static![T](x: T) -> T { return move x; }
    fun pair![T](self: *Self, x: T) -> (i64, T) { return (self.base, move x); }
    fun check![T: Marker![i64]](self: *Self, x: *T) -> i64 { return self.base + x.tag(); }
    fun check_self![T: Marker![Impl]](self: *Self, x: *T) -> Impl { return x.tag(); }
}

struct Badge {
    v: i64;
    fun tag(self: *Self) -> i64 { return self.v; }
}

struct SelfBadge {
    v: i64;
    fun tag(self: *Self) -> Impl { return Impl.{ base: self.v }; }
}

fun identity![T](x: T) -> T { return move x; }
fun inc(n: i64) -> i64 { return n + 1; }

fun call_all![M: Maker](by: *M) -> i64 {
    const z: i64 = by.make![i64]();
    const e1: i64 = by.echo(10);
    const e2: u8 = by.echo![u8](5);
    const opt: i64 = match by.wrap_opt(7) {
        Option.Some(v) => v,
        Option.None => 0,
    };
    const arr = [3, 4];
    const f0: i64 = by.first(arr[..]);
    const t: Task![i64] = by.spawn_echo(11);
    const tv: i64 = wait t;
    const ch: Chan![i64] = by.make_chan![i64]();
    ch <- 13;
    const cv: i64 = <-ch;
    const ap: i64 = by.apply(inc, 20);
    const uv: i64 = match by.lift(17) {
        n: i64 => n,
        _: bool => 0,
    };
    const sz: i64 = M.make_static![i64]();
    const se: i64 = M.echo_static(23);
    const ct1: Task![i64] = cor by.echo(29);
    const ct2: Task![i64] = cor M.echo_static(31);
    return z + e1 + (e2 as i64) + opt + f0 + tv + cv + ap + uv + sz + se + (wait ct1) + (wait ct2);
}

fun call_boxed![B: Boxed![i64], S: Marker![B]](b: *B, badge: *Badge, sb: *S) -> i64 {
    const (a, t) = b.pair(4);
    const c: i64 = b.check(badge);
    const other: B = b.check_self(sb);
    const (a2, _) = other.pair(0);
    return a + t + c + a2;
}

fun fwd_zero![M: Maker, U](by: *M) -> U {
    return by.make![U]();
}

fun via_param![M: Maker, U: Zero](by: *M) -> U {
    return by.make![U]();
}

fun main() {
    const imp = Impl.{ base: 100 };
    const badge = Badge.{ v: 9 };
    const sb = SelfBadge.{ v: 7 };
    println(f"{call_all(imp.&)}");
    println(f"{call_boxed(imp.&, badge.&, sb.&)}");
    println(f"{fwd_zero![Impl, i64](imp.&)} {via_param![Impl, bool](imp.&)}");
}
