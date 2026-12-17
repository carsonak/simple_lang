//@ rule: format.fit
struct P { x: i64; }
struct Own { x: i64; fun fmt(self: *Self, buf: *mut FmtBuf) { buf.write_char('<'); buf.write_str(f"{self.x:03}" as str); buf.write_char('>'); } }
fun show![T](x: T) { println(f"{x:.2f}|{x:>6}"); }
fun main() {
    const low: i64 = -9223372036854775807 - 1;
    const high: u64 = 18446744073709551615;
    const wide: i128 = 170141183460469231731687303715884105727;
    const big: bigint = 123456789012345678901234567890;
    println(f"{0} {7} {10} {99} {100} {12345} {-1} {-100} {low} {high} {wide}");
    println(f"{255:x} {255:X} {255:b} {255:o} {3843:z} {-255:x} {255:#x} {-255:#X} {5:#b} {8:#o} {61:#z}");
    println(f"{low:x} {high:X} {high:b} {big:x} {big:#X} {wide:x}");
    println(f"[{5:4}] [{5:<4}] [{5:^4}] [{5:*>4}] [{-5:04}] [{5:+04}] [{5: }] [{255:#06x}] [{-5:d}]");
    println(f"[{"ab":5}] [{"ab":>5}] [{"ab":-^5}] [{"é":>3}] [{"ab":é^5}] [{"abcdef":3}] [{"ab":s}] [{"a b":>7r}]");
    println(f"{1.5} {0.1} {100000.0} {1000000.0} {1e20} {1.0} {-0.0} {123456789.0} {0.00001}");
    println(f"{1.5:.0f} {2.5:.0f} {0.125:.2f} {1.5:f} {1.5:.3} {1234.5:e} {1234.5:.2E} {1e300:.1f}");
    println(f"[{1.5:8}] [{1.5:<8.2}] [{-1.5:08.2}] [{1.5:+}] [{1.5: .1}]");
    const none = 0.0; const inf = 1.0 / none; const nan = none / none;
    println(f"{inf} {-inf:+} {nan} [{inf:06}] [{nan:+}] {inf:E}");
    const f: bigfloat = 2.5; var r: bigrat = 1; r /= 3;
    println(f"{f} {f:.0} {f:.3f} [{f:08.1}] {f:f} [{r:>6}] [{r:+}] [{r:06}]");
    println(f"[{true:>6}] [{'c':^3}] [{'é':<3}] [{P.{ x: 1 }:>12}] [{Own.{ x: 5 }:>7}] [{():4}] [{Own.{ x: 5 }:r}] [{[1, 2]:8}]");
    println(f"{[1, -2]} {("a", 'b')} {"q\"\n\x01":r} {'\'':r} {'\n':r} {5:r}");
    show(1.0);
}
