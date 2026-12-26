//! Bounded worker pool: producer -> dispatcher -> semaphore-limited workers -> collector.
use std::sync::Arc;
use std::sync::atomic::{AtomicU64, Ordering};
use tokio::runtime::{Builder, Runtime};
use tokio::sync::{Semaphore, mpsc};

struct WorkItem {
    id: i64,
    rounds: i64,
}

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
    let num_tasks = size(10_000);
    let concurrency: usize = 64;

    let runtime = make_runtime();
    let work = async move {
        let (jobs_tx, mut jobs_rx) = mpsc::channel::<WorkItem>(256);
        let (results_tx, mut results_rx) = mpsc::channel::<(i64, u64)>(256);
        let sem = Arc::new(Semaphore::new(concurrency));
        let checksum = Arc::new(AtomicU64::new(0));

        let producer = tokio::spawn(async move {
            for i in 0..num_tasks {
                jobs_tx.send(WorkItem { id: i, rounds: 16 }).await.unwrap();
            }
        });

        let disp_sem = sem.clone();
        let disp_checksum = checksum.clone();
        let dispatcher = tokio::spawn(async move {
            let mut dispatched: i64 = 0;
            let mut workers = Vec::with_capacity(num_tasks as usize);
            while let Some(item) = jobs_rx.recv().await {
                dispatched += 1;
                let tx = results_tx.clone();
                let s = disp_sem.clone();
                let cs = disp_checksum.clone();
                workers.push(tokio::spawn(async move {
                    let _permit = s.acquire().await.unwrap();
                    let mut acc = (item.id as u64).wrapping_mul(0x9E37_79B9_7F4A_7C15);
                    for _ in 0..item.rounds {
                        acc = (acc ^ (acc >> 13)).wrapping_mul(0xBF58_476D_1CE4_E5B9);
                    }
                    cs.fetch_add(acc, Ordering::Relaxed);
                    tx.send((item.id, acc)).await.unwrap();
                }));
            }
            for w in workers {
                w.await.unwrap();
            }
            drop(results_tx);
            dispatched
        });

        let mut received: i64 = 0;
        let mut xor_fold: u64 = 0;
        while let Some((id, h)) = results_rx.recv().await {
            xor_fold ^= h ^ (id as u64);
            received += 1;
        }

        producer.await.unwrap();
        let dispatched = dispatcher.await.unwrap();
        println!(
            "coro dispatched={dispatched} tasks={received} checksum={:x} xor={xor_fold:x}",
            checksum.load(Ordering::Relaxed)
        );
    };
    runtime.block_on(runtime.spawn(work)).unwrap();
}
