//! stdhello - Rust's standard library on C33 Linux: arguments, the
//! environment, files, threads, a channel, time and a collection.

use std::collections::BTreeMap;
use std::sync::mpsc;
use std::time::Instant;
use std::{env, fs, thread};

/// Each thread adds to both halves, which stay equal in every load. The
/// targets of the GCC backend have atomics of at most 32 bits.
#[cfg(target_has_atomic = "64")]
fn atomics() {
    use std::sync::atomic::{AtomicU64, Ordering::SeqCst};
    const BOTH: u64 = 1 << 32 | 1;
    static SUM: AtomicU64 = AtomicU64::new(0);
    let workers: Vec<_> = (0..4)
        .map(|_| {
            thread::spawn(|| {
                for _ in 0..5000 {
                    let old = SUM.fetch_add(BOTH, SeqCst);
                    assert_eq!(old as u32, (old >> 32) as u32);
                }
            })
        })
        .collect();
    workers.into_iter().for_each(|w| w.join().unwrap());
    assert_eq!(SUM.compare_exchange(BOTH, 0, SeqCst, SeqCst), Err(20_000 * BOTH));
    assert_eq!(SUM.swap(7 << 40, SeqCst), 20_000 * BOTH);
    assert_eq!(SUM.load(SeqCst), 7 << 40);
}

#[cfg(not(target_has_atomic = "64"))]
fn atomics() {}

fn main() {
    let start = Instant::now();
    let args: Vec<String> = env::args().collect();
    println!("stdhello: {} args, first {:?}", args.len(), args.first());
    println!("stdhello: HOME={:?}", env::var("HOME").ok());

    let path = env::temp_dir().join("stdhello.txt");
    fs::write(&path, "written by Rust on the C33\n").expect("write");
    let back = fs::read_to_string(&path).expect("read");
    fs::remove_file(&path).expect("remove");
    print!("stdhello: file round trip: {back}");

    let (tx, rx) = mpsc::channel();
    let workers: Vec<_> = (0..4u32)
        .map(|i| {
            let tx = tx.clone();
            thread::Builder::new()
                .stack_size(16 * 1024)
                .spawn(move || tx.send((i, (1..=1000u32).map(|n| n * (i + 1)).sum::<u32>())).unwrap())
                .expect("spawn")
        })
        .collect();
    drop(tx);
    let sums: BTreeMap<u32, u32> = rx.iter().collect();
    for w in workers {
        w.join().unwrap();
    }
    println!("stdhello: thread sums {sums:?}");
    atomics();
    println!("stdhello: done in {:?}", start.elapsed());
}
