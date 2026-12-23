//! Integer arithmetic in a loop, each step of which needs the one before.

fn size(usual: i64) -> i64 {
    std::env::args()
        .nth(1)
        .map_or(usual, |text| text.parse().unwrap())
}

fn mix(rounds: i64) -> u64 {
    let mut acc: u64 = 88172645463325252;
    for i in 0..rounds {
        acc = (acc ^ (acc >> 13))
            .wrapping_mul(0xBF58_476D_1CE4_E5B9)
            .wrapping_add(i as u64);
    }
    acc
}

fn main() {
    println!("{}", mix(size(500_000_000)));
}
