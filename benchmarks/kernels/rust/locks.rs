//! 100 tasks contending on one async Mutex for short critical sections.
use std::sync::Arc;
use tokio::runtime::{Builder, Runtime};
use tokio::sync::Mutex;

fn size(usual: i64) -> i64 {
    std::env::args()
        .nth(1)
        .and_then(|text| text.parse().ok())
        .unwrap_or(usual)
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
    let n = size(1_000_000);
    let num_tasks: i64 = 100;
    let base = n / num_tasks;
    let rem = n % num_tasks;

    let runtime = make_runtime();
    let work = async move {
        let counter = Arc::new(Mutex::new(0i64));
        let mut tasks = Vec::with_capacity(num_tasks as usize);
        for i in 0..num_tasks {
            let iters = if i < rem { base + 1 } else { base };
            let c = counter.clone();
            tasks.push(tokio::spawn(async move {
                for _ in 0..iters {
                    let mut guard = c.lock().await;
                    *guard += 1;
                }
            }));
        }
        for t in tasks {
            t.await.unwrap();
        }
        *counter.lock().await
    };
    println!("{}", runtime.block_on(runtime.spawn(work)).unwrap());
}
