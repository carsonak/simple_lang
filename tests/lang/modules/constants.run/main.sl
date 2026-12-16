//@ rule: const.value
// Constants of other modules stand wherever a constant can: in constants, lengths and
// values, whatever the module is called here.
import sizes;
import sizes.small as tiny;
const AREA = sizes.WIDTH * tiny.HEIGHT;
const NEGATIVE = -sizes.WIDTH;
const ROWS: [tiny.HEIGHT]i64 = [sizes.WIDTH, AREA];
fun last(xs: [sizes.WIDTH]u8) -> u8 { return xs[sizes.WIDTH - 1]; }
fun main() {
    const row = [7 as u8; sizes.WIDTH];
    println(f"{AREA} {NEGATIVE} {ROWS[1]} {last(row)} {sizes.LABEL}");
}
