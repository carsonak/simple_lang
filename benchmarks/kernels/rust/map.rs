//! Fills a hash map with integers and looks each of them up.
use std::collections::HashMap;

fn size(usual: i64) -> i64 {
    std::env::args()
        .nth(1)
        .map_or(usual, |text| text.parse().unwrap())
}

fn main() {
    let n = size(2_000_000);
    let mut map = HashMap::new();
    for i in 0..n {
        map.insert(i * 7919, i);
    }
    let mut total = 0;
    for i in 0..n {
        total += map.get(&(i * 7919)).unwrap_or(&0);
    }
    println!("{total}");
}
