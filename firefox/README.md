# Firefox on the KV260

Firefox ESR 153.9.0 for Linux on the extended core
(`c33mmu-unknown-linux-musl`, `kv260/MMU.md`), with GTK 3 on X11, WebRender
in software and the JIT compilers of `spidermonkey/`.

    sysroot.sh   work/sysroot, from the Buildroot staging directory of the
                 KV260 image and the C++ libraries of clang
    build.sh     the browser, in work/obj/dist/bin
    package.sh   the browser stripped and with omni.ja, in
                 work/obj/dist/firefox with the preferences in defaults/
    guest.sh     the packaged browser in a window on the MMU kernel in
                 wremu-kv260, with screenshots
    qemu.sh      a command with the browser under qemu-c33, in the wr-linux VM
    train.sh     a training session of an instrumented build, in the same VM

The source tree is `spidermonkey/work/src`, and `spidermonkey/fetch.sh`
unpacks it with the patches applied. `patches/0005` there has the parts
outside the JavaScript engine. The build runs on macOS with the clang, lld
and Rust toolchain that `spidermonkey/README.md` names.

    ../spidermonkey/fetch.sh
    ./sysroot.sh
    JOBS=5 ./build.sh
    ./package.sh
    limactl shell wr-linux $PWD/qemu.sh /opt/firefox/firefox --headless \
        --screenshot /out/shot.png https://news.ycombinator.com/

The screenshot is then in `~/wr-linux/firefox-root/out` in the VM. With
`DIST=firefox`, `qemu.sh` runs the packaged browser.

    ./guest.sh https://news.ycombinator.com/

## Configuration

These parts are off: WebRTC, the crash reporter, the sandbox, the updater,
audio, speech, printing, accessibility and the sandboxed WebAssembly
libraries. Each requires either a port or a library that is not in the image.

`defaults/kv260.js` goes to `browser/defaults/preferences`, which is read after
the preferences in omni.ja. A file in `defaults/pref` is read before them. The
profile of a session is in `~/.config/mozilla/firefox`, and the caches are in
`~/.cache/mozilla/firefox`.

## Profile-guided build

The compilers place and inline code from block counts of a training session:
a start, pages of Mozilla's training set, and one page over HTTPS. `OBJ=NAME`
selects the build directory `work/NAME`.

    OBJ=obj-gen JOBS=5 ./build.sh --enable-profile-generate=cross
    limactl shell wr-linux $PWD/train.sh
    P=../host-tools/toolchain-c33/work/llvm-build/bin/llvm-profdata
    $P merge -o work/firefox.profdata work/pgo/*.profraw
    JOBS=5 ./build.sh --enable-profile-use=cross --enable-lto=cross,thin \
        --with-pgo-profile-path=$PWD/work/firefox.profdata

The counts are taken before code generation, so a profile stays valid after a
change to the C33 backend.

## Rebuilding

- Cargo takes a vendored crate as constant. After a change to one, run
  `spidermonkey/cargo-checksum.py`, then delete `release/build/CRATE` in
  `work/obj` and `work/obj/c33mmu-unknown-linux-musl`, and
  `work/obj/c33mmu-unknown-linux-musl/release/libgkrust.*`.
- rustc links to LLVM statically. After a change to the C33 backend, run
  `rust/build-rustc-llvm.sh` and `rust/build-std.sh`, and delete the two
  `release` directories.
- A `moz.build` with new files or exported headers takes
  effect after `CONFIGURE_ONLY=1 RECONFIGURE=1 ./build.sh`.
