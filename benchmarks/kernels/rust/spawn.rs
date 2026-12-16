//! Starts tasks one after the other and waits for the result of each.
use tokio::runtime::Runtime;

fn size(usual: i64) -> i64 {
    std::env::args().nth(1).map_or(usual, |text| text.parse().unwrap())
}

fn main() {
    let n = size(500_000);
    let total = Runtime::new().unwrap().block_on(async {
        let mut total = 0;
        for i in 0..n {
            total += tokio::spawn(async move { i * 2 }).await.unwrap();
        }
        total
    });
    println!("{total}");
}
