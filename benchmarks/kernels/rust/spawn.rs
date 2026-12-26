//! Starts tasks one after the other and waits for the result of each.
use tokio::runtime::{Builder, Runtime};

fn size(usual: i64) -> i64 {
    std::env::args()
        .nth(1)
        .map_or(usual, |text| text.parse().unwrap())
}

fn make_runtime() -> Runtime {
    let mut builder = Builder::new_multi_thread();
    if let Ok(val) = std::env::var("TOKIO_WORKER_THREADS")
        && let Ok(n) = val.parse::<usize>()
        && n > 0
    {
        builder.worker_threads(n);
    }
    builder.build().unwrap()
}

fn main() {
    let n = size(500_000);
    let work = async move {
        let mut total = 0;
        for i in 0..n {
            total += tokio::spawn(async move { i * 2 }).await.unwrap();
        }
        total
    };
    // In a task of its own: `block_on` runs on the main thread, outside of the workers,
    // and would wake two threads for each task. Go's `main` is a goroutine too.
    let runtime = make_runtime();
    println!("{}", runtime.block_on(runtime.spawn(work)).unwrap());
}
