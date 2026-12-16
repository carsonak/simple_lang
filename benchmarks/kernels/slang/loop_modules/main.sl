/// The kernel `loop`, split over modules. The function that every step calls lies in
/// another module, so it takes longer than `loop` if calls between modules cost more.
import arguments;
import numbers.mixing;

fun mix(rounds: i64) -> u64 {
    var acc: u64 = 88172645463325252;
    for i <- 0..rounds { acc = mixing.step(acc, i as u64); }
    return acc;
}

fun main() { println(f"{mix(arguments.size(500_000_000))}"); }
