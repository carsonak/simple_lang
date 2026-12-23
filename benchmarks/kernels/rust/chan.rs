//! Sends integers from one task to another through a channel of 256. The tasks are threads: the standard library has no others.
use std::sync::mpsc::sync_channel;
use std::thread;

fn size(usual: i64) -> i64 {
    std::env::args()
        .nth(1)
        .map_or(usual, |text| text.parse().unwrap())
}

fn main() {
    let n = size(3_000_000);
    let (sender, receiver) = sync_channel(256);
    let task = thread::spawn(move || {
        for i in 0..n {
            sender.send(i).unwrap();
        }
    });
    let mut total = 0;
    for _ in 0..n {
        total += receiver.recv().unwrap();
    }
    task.join().unwrap();
    println!("{total}");
}
