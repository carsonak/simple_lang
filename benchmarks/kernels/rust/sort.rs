//! Sorts random integers with the sort of the standard library.

fn size(usual: i64) -> i64 {
    std::env::args()
        .nth(1)
        .map_or(usual, |text| text.parse().unwrap())
}

fn main() {
    let mut values = Vec::new();
    let mut x: u64 = 88172645463325252;
    for _ in 0..size(50_000) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        values.push((x >> 1) as i64);
    }
    values.sort_unstable();
    let mut check: u64 = 0;
    for value in &values {
        check = check.wrapping_mul(31).wrapping_add(*value as u64);
    }
    println!("{check}");
}
