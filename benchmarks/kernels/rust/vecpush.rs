//! Grows a list of a million integers, again and again.
use std::hint::black_box;

fn size(usual: i64) -> i64 {
    std::env::args()
        .nth(1)
        .map_or(usual, |text| text.parse().unwrap())
}

fn main() {
    let mut total = 0;
    for _ in 0..size(100) {
        let mut values = Vec::new();
        for i in 0..1_000_000_i64 {
            values.push(i);
        }
        // Otherwise the list, which nothing reads, could be left out.
        total += black_box(&values).len();
    }
    println!("{total}");
}
