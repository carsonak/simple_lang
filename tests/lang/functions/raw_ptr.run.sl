//@ rule: unsafe.raw
//@ rule: unsafe.rawptr
// What an `@[unsafe]` function does with a RawPtr, and how ordinary code uses a type
// that holds one.
extern "C" fun malloc(size: usize) -> RawPtr;
extern "C" fun free(p: RawPtr);

struct Pair {
    raw: RawPtr;

    @[unsafe]
    pub fun new(a: i64, b: i64) -> Self {
        const raw = malloc(16);
        ptr_write![i64](raw, a);
        ptr_write![i64](ptr_offset(raw, 8), b);
        return Pair.{ raw: raw };
    }

    @[unsafe]
    pub fun get(self: *Self, at: usize) -> *i64 {
        return ptr_offset(self.raw, at * 8) as *i64;
    }

    @[unsafe]
    pub fun items(self: *mut Self) -> []mut i64 { return slice_from_raw![i64](self.raw, 2); }

    @[unsafe]
    pub fun drop(self: *mut Self) { free(self.raw); println("freed"); }
}

@[unsafe]
fun addresses() -> bool {
    const x: i64 = 5;
    const p = x.& as RawPtr;
    const same = (p as usize) as RawPtr;
    const copy = p;
    return p == same and copy != (0 as RawPtr) and ptr_read![i64](p) == 5 and (p as *i64).* == 5;
}

fun main() {
    var pair = Pair(3, 4);
    pair.items()[1] = 40;
    const moved = move pair;
    println(f"{moved.get(0).*} {moved.get(1).*} {addresses()} {size_of![RawPtr]()}");
}
