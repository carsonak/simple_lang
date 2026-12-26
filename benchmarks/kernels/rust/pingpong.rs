//! Two tasks exchanging integers back and forth over two lockstep channels.
//! Tokio mpsc channels require capacity >= 1; strict ping-pong keeps at most one item in flight.
use tokio::runtime::{Builder, Runtime};
use tokio::sync::mpsc;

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
        let (ping_tx, mut ping_rx) = mpsc::channel::<i64>(1);
        let (pong_tx, mut pong_rx) = mpsc::channel::<i64>(1);
        let peer = tokio::spawn(async move {
            for _ in 0..n {
                let v = ping_rx.recv().await.unwrap();
                pong_tx.send(v + 1).await.unwrap();
            }
        });
        let mut total: i64 = 0;
        for i in 0..n {
            ping_tx.send(i).await.unwrap();
            total += pong_rx.recv().await.unwrap();
        }
        peer.await.unwrap();
        total
    };
    println!("{}", runtime.block_on(runtime.spawn(work)).unwrap());
}
