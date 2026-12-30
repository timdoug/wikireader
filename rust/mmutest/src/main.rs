//! mmutest - the standard library on Linux on the extended core: what a
//! system with an MMU and several processors has beyond stdhello and
//! unwindtest. With a path as argument, also a shared library (plugin/),
//! loaded with dlopen, which takes a dynamically linked mmutest.

use std::backtrace::Backtrace;
use std::cell::RefCell;
use std::ffi::{CString, c_char, c_int, c_void};
use std::hint::black_box;
use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::os::unix::process::ExitStatusExt;
use std::process::{Command, Stdio};
use std::sync::atomic::{AtomicU8, AtomicU16, AtomicU32, AtomicU64, Ordering};
use std::sync::{Arc, Barrier, Condvar, Mutex, OnceLock, RwLock};
use std::{env, fs, thread};

fn pass(what: &str) {
    println!("mmutest: {what} ok");
}

fn threads() {
    const THREADS: u32 = 8;
    const ROUNDS: u32 = 20_000;
    let (byte, half, word) = (AtomicU8::new(0), AtomicU16::new(0), AtomicU32::new(0));
    // Both halves always hold the same value.
    const BOTH: u64 = 1 << 32 | 1;
    let double = AtomicU64::new(0);
    let total = Mutex::new(0u64);
    let list = RwLock::new(Vec::new());
    let once = OnceLock::new();
    let barrier = Barrier::new(THREADS as usize);
    thread::scope(|s| {
        for t in 0..THREADS {
            let (byte, half, word, double, total, list, once, barrier) =
                (&byte, &half, &word, &double, &total, &list, &once, &barrier);
            s.spawn(move || {
                barrier.wait();
                assert_eq!(*once.get_or_init(|| 42), 42);
                for i in 0..ROUNDS {
                    byte.fetch_add(1, Ordering::Relaxed);
                    half.fetch_add(3, Ordering::AcqRel);
                    word.fetch_xor(1 << (i % 32), Ordering::SeqCst);
                    let old = double.fetch_add(BOTH, Ordering::AcqRel);
                    assert_eq!(old as u32, (old >> 32) as u32);
                    let now = double.load(Ordering::Acquire);
                    assert_eq!(now as u32, (now >> 32) as u32);
                    if i % 16 == 0 {
                        *total.lock().unwrap() += u64::from(i) << 20;
                    }
                    if i % 1000 == 0 {
                        list.write().unwrap().push(t * ROUNDS + i);
                    } else if i % 100 == 0 {
                        assert!(list.read().unwrap().len() <= (THREADS * ROUNDS / 1000) as usize);
                    }
                }
            });
        }
    });
    let n = THREADS * ROUNDS;
    assert_eq!(byte.into_inner(), n as u8);
    assert_eq!(half.into_inner(), (n * 3) as u16);
    assert_eq!(word.into_inner(), 0);
    assert_eq!(double.into_inner(), u64::from(n) * BOTH);
    let sum: u64 = (0..u64::from(ROUNDS)).step_by(16).map(|i| i << 20).sum();
    assert_eq!(total.into_inner().unwrap(), sum * u64::from(THREADS));
    let mut list = list.into_inner().unwrap();
    list.sort();
    list.dedup();
    assert_eq!(list.len() as u32, n / 1000);

    // A token passed around through a condition variable.
    let turn = Arc::new((Mutex::new(0u32), Condvar::new()));
    let workers: Vec<_> = (0..4)
        .map(|me| {
            let turn = turn.clone();
            thread::spawn(move || {
                for _ in 0..200 {
                    let mut t = turn.1.wait_while(turn.0.lock().unwrap(), |t| *t % 4 != me).unwrap();
                    *t += 1;
                    turn.1.notify_all();
                }
            })
        })
        .collect();
    workers.into_iter().for_each(|w| w.join().unwrap());
    assert_eq!(*turn.0.lock().unwrap(), 800);
    pass("threads");
}

static DROPPED: AtomicU32 = AtomicU32::new(0);

struct Local(u32);

impl Drop for Local {
    fn drop(&mut self) {
        DROPPED.fetch_add(self.0, Ordering::SeqCst);
    }
}

thread_local! {
    static LOCAL: RefCell<Local> = const { RefCell::new(Local(0)) };
}

fn thread_locals() {
    let workers: Vec<_> =
        (1..=4).map(|n| thread::spawn(move || LOCAL.with(|l| l.borrow_mut().0 = n))).collect();
    workers.into_iter().for_each(|w| w.join().unwrap());
    assert_eq!(DROPPED.load(Ordering::SeqCst), 10);
    LOCAL.with(|l| assert_eq!(l.borrow().0, 0));
    pass("thread locals");
}

fn numbers() {
    let x: f64 = black_box("1.2345678901234567e-7").parse().unwrap();
    assert_eq!(format!("{x:e}"), "1.2345678901234566e-7");
    assert_eq!(x.to_bits(), 0x3e80_91f1_667f_0595);
    assert_eq!(black_box(2.0f64).sqrt().to_bits(), 0x3ff6_a09e_667f_3bcd);
    assert_eq!(black_box(1.0f32) / black_box(3.0), 0.333_333_34);
    assert_eq!(black_box(0.1f64).mul_add(10.0, -1.0), 5.551115123125783e-17);
    assert_eq!(black_box(-1.5e10f64) as i32, i32::MIN);
    assert_eq!(black_box(f64::NAN) as u64, 0);
    assert_eq!(black_box(1u64 << 63) as f64, 9223372036854775808.0);
    let big = black_box(0x0123_4567_89ab_cdef_u128 << 40);
    assert_eq!(big * 1_000_003 / 1_000_003, big);
    assert_eq!(black_box(-7i64).rem_euclid(3), 2);
    pass("numbers");
}

fn processes(me: &str) {
    let mut child = Command::new(me)
        .arg("cat")
        .env("MMUTEST", "from the parent")
        .stdin(Stdio::piped())
        .stdout(Stdio::piped())
        .spawn()
        .unwrap();
    child.stdin.take().unwrap().write_all(&[b'x'; 100_000]).unwrap();
    let output = child.wait_with_output().unwrap();
    assert_eq!(output.stdout, b"from the parent: 100000");
    assert_eq!(output.status.code(), Some(7));
    pass("processes");

    let output = Command::new(me).arg("overflow").output().unwrap();
    let message = String::from_utf8_lossy(&output.stderr);
    assert!(message.contains("has overflowed its stack"), "{:?} {message}", output.status);
    assert_eq!(output.status.signal(), Some(6), "{message}");
    pass("stack overflow");

    let output = Command::new(me).arg("panic").env("RUST_BACKTRACE", "1").output().unwrap();
    let message = String::from_utf8_lossy(&output.stderr);
    assert_eq!(output.status.code(), Some(101), "{message}");
    assert!(message.contains("deliberate_panic") && message.contains("main.rs:"), "{message}");
    pass("panic backtrace");
}

fn network() {
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let address = listener.local_addr().unwrap();
    let client = thread::spawn(move || {
        let mut stream = TcpStream::connect(address).unwrap();
        stream.write_all(b"ping").unwrap();
        let mut reply = String::new();
        stream.read_to_string(&mut reply).unwrap();
        reply
    });
    let (mut stream, _) = listener.accept().unwrap();
    let mut request = [0; 4];
    stream.read_exact(&mut request).unwrap();
    stream.write_all(&[&request[..], b" pong"].concat()).unwrap();
    drop(stream);
    assert_eq!(client.join().unwrap(), "ping pong");
    pass("network");
}

fn plugin(path: &str) {
    unsafe extern "C" {
        fn dlopen(path: *const c_char, flags: c_int) -> *mut c_void;
        fn dlsym(handle: *mut c_void, name: *const c_char) -> *mut c_void;
    }
    let path = CString::new(path).unwrap();
    let call = unsafe {
        let handle = dlopen(path.as_ptr(), 2);
        assert!(!handle.is_null(), "dlopen");
        let address = dlsym(handle, c"plugin_call".as_ptr());
        assert!(!address.is_null(), "dlsym");
        std::mem::transmute::<*mut c_void, extern "C" fn(u32) -> u32>(address)
    };
    assert_eq!(call(0), 1014);
    assert_eq!(call(1), 1023);
    // A new thread has thread locals of its own.
    assert_eq!(thread::spawn(move || call(2)).join().unwrap(), 1013);
    assert_eq!(call(7), 1039);
    pass("shared library");
}

#[inline(never)]
fn overflow(n: u32) -> u32 {
    let frame = black_box([n; 64]);
    if n == u32::MAX { 0 } else { overflow(n + 1) + frame[(n % 64) as usize] }
}

#[inline(never)]
fn deliberate_panic(n: u32) {
    if black_box(n) != 0 {
        panic!("on purpose");
    }
}

fn main() {
    let args: Vec<String> = env::args().collect();
    match args.get(1).map(String::as_str) {
        Some("cat") => {
            let mut input = Vec::new();
            std::io::stdin().read_to_end(&mut input).unwrap();
            print!("{}: {}", env::var("MMUTEST").unwrap(), input.len());
            std::process::exit(7);
        }
        Some("overflow") => {
            // std installs a handler for the stacks of spawned threads; with
            // musl an overflow of the main thread is an ordinary SIGSEGV.
            thread::spawn(|| println!("{}", overflow(0))).join().unwrap();
            return;
        }
        Some("panic") => {
            deliberate_panic(1);
            return;
        }
        _ => {}
    }
    threads();
    thread_locals();
    numbers();
    let me = fs::canonicalize(env::current_exe().unwrap()).unwrap();
    processes(me.to_str().unwrap());
    network();
    let trace = Backtrace::force_capture().to_string();
    assert!(trace.contains("mmutest/src/main.rs:"), "{trace}");
    pass("backtrace");
    if let Some(path) = args.get(1) {
        plugin(path);
    }
    println!("mmutest: PASS");
}
