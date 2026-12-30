//! A Rust shared library that mmutest loads with dlopen: it has thread-local
//! storage and a static with an address in it, and catches a panic.

use std::cell::Cell;
use std::panic;

static NAMES: [&str; 3] = ["zero", "one", "two"];

thread_local! {
    static CALLS: Cell<u32> = const { Cell::new(100) };
}

#[unsafe(no_mangle)]
pub extern "C" fn plugin_call(index: u32) -> u32 {
    let calls = CALLS.with(|c| {
        c.set(c.get() + 1);
        c.get()
    });
    let length = panic::catch_unwind(|| NAMES[index as usize].len() as u32).unwrap_or(9);
    calls * 10 + length
}
