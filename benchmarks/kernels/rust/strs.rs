//! Makes short texts with two numbers in them.

fn size(usual: i64) -> i64 {
    std::env::args()
        .nth(1)
        .map_or(usual, |text| text.parse().unwrap())
}

fn main() {
    let mut total = 0;
    for i in 0..size(5_000_000) {
        let text = format!("item-{i}-{}", i * 3);
        total += text.len();
    }
    println!("{total}");
}
