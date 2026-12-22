//@ rule: coroutine.same_result
//@ matrix: workers=1,4 level=0,1,2,3

fun sum_after(n: i64) -> i64 {
    yield;
    var sum = 7;
    for i <- 0..n { sum += i; }
    return sum;
}

/// A loop over a slice may have nothing to go through either.
fun sum_of(all: []i64) -> i64 {
    yield;
    var sum = 7;
    for x <- all { sum += x; }
    return sum;
}

fun halvings(from: i64) -> i64 {
    yield;
    var n = from;
    var rounds = 100;
    for n > 1 { n /= 2; rounds += 1; }
    return rounds;
}

/// A variable that a loop would change keeps its value when there is no round.
fun main() {
    const numbers = [10, 20, 30];
    for n <- [0, 1, 5, 1000] {
        const t = cor sum_after(n);
        println(f"sum {n}: {wait t} {sum_after(n)}");
    }
    for n <- (0 as usize)..4 {
        const t = cor sum_of(numbers[..n]);
        println(f"slice {n}: {wait t} {sum_of(numbers[..n])}");
    }
    for n <- [0, 1, 2, 1024] {
        const t = cor halvings(n);
        println(f"halvings {n}: {wait t} {halvings(n)}");
    }
}
