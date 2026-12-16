//@ rule: const.value
import sizes;
const LIMIT = sizes.limit(); //~ S0003
const MISSING = sizes.MISSING; //~ S0003
fun main() {
    const sizes = 3;
    const row: [sizes.WIDTH]u8 = [0; 4]; //~ S0007
}
