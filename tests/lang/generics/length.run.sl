//@ rule: generic.length
const SIZE = 4;

fun sum![N: usize](a: [N]i64) -> i64 {
    var total: i64 = 0;
    for x <- a { total += x; }
    return total * 100 + N as i64;
}

fun zeros![N: usize]() -> [N]i64 {
    return [0; N];
}

fun swap![T: Copy, N: usize](a: [N]T, b: [N]T) -> ([N]T, [N]T) {
    return (b, a);
}

struct Grid![T, W: usize, H: usize] {
    cells: [H][W]T;
    fun width(self: *Self) -> usize { return W; }
    fun at(self: *Self, x: usize, y: usize) -> *T { return self.cells[y][x].&; }
}

/// Calls others with its own length, also by inference.
fun join![N: usize](a: [N]i64) -> usize {
    var b: [N]i64 = zeros![N]();
    b[0] = sum(a);
    return b.len() + swap(a, b).0.len();
}

fun size![T, N: usize](a: *[N]T) -> usize { return size_of![T]() * N; }

fun main() {
    println(sum([1, 2, 3]));
    println(sum([]));
    println(zeros![3]());
    println(zeros![SIZE]());
    println(swap([1, 2], [3, 4]));
    const g = Grid![char, 2, 3].{ cells: [['a', 'b'], ['c', 'd'], ['e', 'f']] };
    println(f"{g.width()} {g.at(1, 2).*}");
    println(join([1, 2]));
    const bytes: [5]u8 = [1, 2, 3, 4, 5];
    println(size(bytes.&));
}
