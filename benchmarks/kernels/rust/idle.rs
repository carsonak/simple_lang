//! Many tasks parked simultaneously waiting for one gate to close; measures peak RSS.
use std::sync::Arc;
use std::sync::atomic::{AtomicI64, Ordering};
use tokio::runtime::{Builder, Runtime};
use tokio::sync::Semaphore;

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
    let runtime = make_runtime();
    let work = async move {
        let gate = Arc::new(Semaphore::new(0));
        let started = Arc::new(AtomicI64::new(0));
        let mut tasks = Vec::with_capacity(n as usize);
        for _ in 0..n {
            let g = gate.clone();
            let s = started.clone();
            tasks.push(tokio::spawn(async move {
                s.fetch_add(1, Ordering::Relaxed);
                let _ = g.acquire().await;
            }));
        }
        while started.load(Ordering::Relaxed) < n {
            tokio::task::yield_now().await;
        }
        tokio::task::yield_now().await;
        gate.close();
        for t in tasks {
            t.await.unwrap();
        }
    };
    runtime.block_on(runtime.spawn(work)).unwrap();
    println!("ok");
}
