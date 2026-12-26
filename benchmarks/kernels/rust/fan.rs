//! Fan-out / fan-in: 1 producer, 100 workers, and 1 collector over bounded channels.
use std::sync::Arc;
use tokio::runtime::{Builder, Runtime};
use tokio::sync::{Mutex, mpsc};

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
        let (jobs_tx, jobs_rx) = mpsc::channel::<i64>(256);
        let (results_tx, mut results_rx) = mpsc::channel::<i64>(256);
        let shared_rx = Arc::new(Mutex::new(jobs_rx));

        let producer = tokio::spawn(async move {
            for i in 0..n {
                jobs_tx.send(i).await.unwrap();
            }
        });

        let mut workers = Vec::with_capacity(100);
        for _ in 0..100 {
            let rx = shared_rx.clone();
            let tx = results_tx.clone();
            workers.push(tokio::spawn(async move {
                loop {
                    let next = rx.lock().await.recv().await;
                    match next {
                        Some(v) => tx.send(v * 2 + 1).await.unwrap(),
                        None => break,
                    }
                }
            }));
        }
        drop(results_tx);

        let mut total: i64 = 0;
        while let Some(v) = results_rx.recv().await {
            total += v;
        }
        producer.await.unwrap();
        for w in workers {
            w.await.unwrap();
        }
        total
    };
    println!("{}", runtime.block_on(runtime.spawn(work)).unwrap());
}
