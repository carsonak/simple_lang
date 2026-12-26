//@ rule: generic.interface
// Rejected calls to interface methods through type-parameter bounds and interface values.

interface Sink {
    fun put(self: *mut Self, n: i64);
}

interface Source {
    fun send![S: Sink](self: *Self, to: *mut S) -> bool;
}

interface Maker {
    fun make![T: Zero](self: *Self) -> T;
    fun echo![T](self: *Self, x: T) -> T;
    fun make_static![T: Zero]() -> T;
    fun echo_static![T](x: T) -> T;
    fun unit(self: *Self) -> i64;
    fun static_unit() -> i64;
}

interface Area {
    fun area(self: *Self) -> i64;
}

struct Plain {
    fun make![T: Zero](self: *Self) -> T { return T(); }
    fun echo![T](self: *Self, x: T) -> T { return move x; }
    fun make_static![T: Zero]() -> T { return T(); }
    fun echo_static![T](x: T) -> T { return move x; }
    fun unit(self: *Self) -> i64 { return 0; }
    fun static_unit() -> i64 { return 0; }
}

struct NotSink { x: i64; }

// Explicit and inferred bound violations in uninstantiated generic bodies.
fun bad_zero![M: Maker](by: *M) -> *i64 {
    return by.make![*i64](); //~ S0008
}

fun bad_sink_explicit![F: Source](from: *F, ns: *mut NotSink) -> bool {
    return from.send![NotSink](ns); //~ S0008
}

fun bad_sink_inferred![F: Source](from: *F, ns: *mut NotSink) -> bool {
    return from.send(ns); //~ S0008
}

fun bad_sink_param![F: Source, U](from: *F, u: *mut U) -> bool {
    return from.send(u); //~ S0008
}

// Wrong type-argument arity and unexpected type arguments.
fun bad_arity![M: Maker](by: *M) {
    _ = by.make![i64, bool](); //~ S0009
    _ = M.make_static![i64, bool](); //~ S0009
    _ = by.unit![i64](); //~ S0009
    _ = M.static_unit![i64](); //~ S0009
}

fun bad_iface_value(a: *Area) {
    _ = a.area![i64](); //~ S0009
}

fun bad_copy_dup![T: Copy](x: *T) {
    _ = x.dup![i64](); //~ S0009
}

// Uninferrable method type parameters.
fun bad_infer![M: Maker](by: *M) {
    _ = by.make(); //~ S0022
    _ = M.make_static(); //~ S0022
}

// Argument type mismatch and void-result misuse caught inside uninstantiated generic bodies.
fun bad_arg_types![M: Maker, S: Sink](by: *M, s: *mut S) {
    _ = by.echo![i64]("hi"); //~ S0010
    _ = M.echo_static![i64]("hi"); //~ S0010
    const bad = s.put(1); //~ S0010
    _ = bad;
}

// Zero need propagated from generic interface method fails when instantiated with `*i64`.
fun fwd_zero![M: Maker, U](by: *M) -> U {
    return by.make![U]();
}

fun use_bad_zero(p: *Plain) {
    _ = fwd_zero![Plain, *i64](p); //~ S0020
}
