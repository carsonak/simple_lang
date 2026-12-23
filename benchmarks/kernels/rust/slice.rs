//! Adds up a million integers, again and again, after changing one.

fn size(usual: i64) -> i64 {
    std::env::args()
        .nth(1)
        .map_or(usual, |text| text.parse().unwrap())
}

#[inline(never)]
fn sum(values: &[i64]) -> i64 {
    let mut total = 0;
    for value in values {
        total += value;
    }
    total
}

fn main() {
    let mut values = Vec::new();
    for i in 0..1_000_000 {
        values.push(i);
    }
    let mut total = 0;
    for round in 0..size(1000) {
        // Otherwise the sum could be taken out of the loop, being always the same.
        values[(round % 1000) as usize] = round * 3;
        total += sum(&values) ^ round;
    }
    println!("{total}");
}
