//@ rule: share.atomic
//@ matrix: workers=1,2,4,64 monitor=on,off
import std.sync;

struct Counters { hits: sync.Atomic![u32]; open: sync.Atomic![bool]; name: str; }

fun add![T: Word + Numeric](a: *sync.Atomic![T], by: T) { for _ <- 0..20000 { _ = a.fetch_add(by); } }
/// Four tasks; the sum shows whether one was lost.
fun race![T: Word + Numeric](by: T) -> T {
    const a = sync.Atomic![T]();
    const t = cor add(a.&, by); const u = cor add(a.&, by);
    const v = cor add(a.&, by); const w = cor add(a.&, by);
    wait t; wait u; wait v; wait w;
    return a.load();
}
fun neighbours(a: *[4]sync.Atomic![u8], i: usize) { for _ <- 0..1000 { _ = a.*[i].fetch_add(1); } }
/// A lock made of one `bool`.
fun locked(lock: *sync.Atomic![bool], at: *sync.Atomic![i64]) {
    for _ <- 0..2000 {
        for not lock.compare_exchange(false, true) { }
        at.store(at.load() + 1);
        lock.store(false);
    }
}

fun main() {
    println(f"{race(1 as i64)} {race(3 as u64)} {race(-1 as i32)} {race(1 as u16)} {race(1 as i8)} {race(1 as usize)}");
    const c = sync.Atomic(initial: 'a');
    println(f"{c.swap('é')} {c.compare_exchange('a', 'b')} {c.load()} {c.compare_exchange('é', 'z')} {c.load()}");
    const b = sync.Atomic![bool]();
    println(f"{b.swap(true)} {b.swap(true)} {b.compare_exchange(true, false)} {b.load()}");
    const n = sync.Atomic(initial: 5);
    println(f"{n.fetch_sub(7)} {n.load()}");
    const small = sync.Atomic![u8](initial: 255);
    println(f"{small.fetch_add(2)} {small.load()}");
    const all: Counters = Counters();
    _ = all.hits.fetch_add(1);
    all.open.store(true);
    println(f"{all.hits.load()} {all.open.load()} '{all.name}'");
    const bytes: [4]sync.Atomic![u8] = [sync.Atomic![u8](), sync.Atomic![u8](), sync.Atomic![u8](), sync.Atomic![u8]()];
    const p = cor neighbours(bytes.&, 0); const q = cor neighbours(bytes.&, 1); const r = cor neighbours(bytes.&, 2);
    wait p; wait q; wait r;
    println(f"{bytes[0].load()} {bytes[1].load()} {bytes[2].load()} {bytes[3].load()}");
    const lock = sync.Atomic![bool]();
    const at = sync.Atomic![i64]();
    const x = cor locked(lock.&, at.&); const y = cor locked(lock.&, at.&);
    wait x; wait y;
    println(f"{at.load()}");
}
