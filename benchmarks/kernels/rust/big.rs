//! Adds numbers that get long: the Fibonacci numbers.
use num_bigint::BigUint;

fn size(usual: i64) -> i64 {
    std::env::args()
        .nth(1)
        .map_or(usual, |text| text.parse().unwrap())
}

fn main() {
    let mut a = BigUint::from(0u32);
    let mut b = BigUint::from(1u32);
    for _ in 0..size(100_000) {
        a += &b;
        std::mem::swap(&mut a, &mut b);
    }
    println!("{}", b % 1_000_000_007u32);
}
