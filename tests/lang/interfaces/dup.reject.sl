//@ rule: dup.fit
import std.core;
import std.random;
import std.sync;

struct HoldsRaw { p: RawPtr; }
struct HoldsAtomic { a: sync.Atomic![i64]; }
struct HoldsMutex { m: sync.Mutex![i64]; }

struct HasDrop {
    x: i64;
    fun drop(self: *mut Self) {}
}

@[no_dup]
struct MarkedStruct { x: i64; }

@[no_dup]
enum MarkedEnum { A(i64), B }

@[no_dup("bad")] //~ S0052
struct BadMark { x: i64; }

fun need_dup![T: core.Dup](x: *T) -> T {
    return x.dup();
}

fun need_copy![T: Copy](x: *T) -> T {
    return x.*;
}

@[unsafe]
fun main() {
    var raw = 0 as RawPtr;
    _ = need_dup(raw.&); //~ S0008
    _ = need_copy(raw.&); //~ S0008

    const hr = HoldsRaw.{ p: 0 as RawPtr };
    _ = need_dup(hr.&); //~ S0008

    const ha = HoldsAtomic.{ a: sync.Atomic![i64]() };
    _ = need_dup(ha.&); //~ S0008
    _ = need_copy(ha.&); //~ S0008

    const hm = HoldsMutex.{ m: sync.Mutex(0) };
    _ = need_dup(hm.&); //~ S0008

    const hd = HasDrop.{ x: 1 };
    _ = need_dup(hd.&); //~ S0008

    const ms = MarkedStruct.{ x: 1 };
    _ = need_dup(ms.&); //~ S0008

    const me = MarkedEnum.A(1);
    _ = need_dup(me.&); //~ S0008

    const cell = core.Cell(1);
    _ = need_dup(cell.&); //~ S0008
    _ = need_copy(cell.&); //~ S0008

    const rc = core.RefCell(1);
    _ = need_dup(rc.&); //~ S0008

    const rng = random.Random.seeded(1);
    _ = rng.dup(); //~ S0030
}
