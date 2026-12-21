//@ rule: simd.type
fun main() {
    const z = Simd![u32, 4]();
    println(f"{z} {z.len()} {z.any()} {z.all()}");

    const a = Simd![u32, 4].from_array([10, 20, 30, 40]);
    const b = Simd![u32, 4].splat(3);
    const c = a + b;
    const d = a - b;
    const e = a * b;
    const q = a / b;
    println(f"{c} {d} {e} {q}");
    println(f"{c.get(0)} {c.get(3)} {a == a} {a != b}");

    const s = a.set(2, 99);
    const arr = s.to_array();
    println(f"{s} {arr[2]}");

    const shuf = a.shuffle(b, [0, 4, 3, 7]);
    println(f"{shuf}");

    const red = Simd![u32, 4].from_array([1, 2, 4, 8]);
    println(f"{red.reduce_add()} {red.reduce_or()} {red.reduce_and()} {red.reduce_xor()} {red.any()} {red.all()}");

    const bw = (a & b) | (a ^ b);
    const sh = (b << Simd![u32, 4].splat(2)) >> Simd![u32, 4].splat(1);
    const inv = (~Simd![u8, 2].from_array([0, 255]));
    println(f"{bw} {sh} {inv}");

    const w1 = Simd![u8, 2].from_array([250, 5]).wrapping_add(Simd![u8, 2].from_array([10, 10]));
    const w2 = Simd![u8, 2].from_array([5, 20]).wrapping_sub(Simd![u8, 2].from_array([10, 5]));
    const w3 = Simd![u8, 2].from_array([20, 3]).wrapping_mul(Simd![u8, 2].from_array([20, 4]));
    const w4 = Simd![i8, 2].from_array([-128, 5]).wrapping_neg();
    println(f"{w1} {w2} {w3} {w4}");

    var buf: [6]u32 = [0, 100, 200, 300, 400, 0];
    const loaded = Simd![u32, 4].load(buf[..], 1);
    println(f"{loaded}");
    (loaded + Simd![u32, 4].splat(1)).store(buf[..], 2);
    println(f"{buf[2]} {buf[3]} {buf[4]} {buf[5]}");

    const f1 = Simd![f64, 2].from_array([1.5, 4.0]);
    const f2 = Simd![f64, 2].splat(2.0);
    println(f"{f1 + f2} {f1 * f2} {-f1} {f1.reduce_add()}");
}
