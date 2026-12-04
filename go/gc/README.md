# Go 1.27.4 on C33

This port of the standard Go distribution recognizes `linux/c33` and builds
native FDPIC Linux executables. The `gc` backend uses Go's stack ABI0, and
`cmd/link` hands C33 ELF32 RELA objects to the existing LLVM linker.
The link separates read-only data from code to reduce the size of each
segment the no-MMU loader must allocate contiguously. The runtime reserves
physically backed regions for the heap.

Build with a Go 1.27.4 installation and the repository's C33 LLVM and
musl SDK. Use a kernel built from the current Linux overlay so it can
recognize a Go stack in an anonymous mapping below the exec stack. The
build defaults to three jobs and keeps its toolchain and cache under
`go/work/gc`.

```sh
go/gc/build.sh
go/gc/test.sh
```

Build a program from the repository root with the patched Go command and
the host C33 clang driver. `CC` selects the driver for the FDPIC link.

```sh
sdk=$PWD/go/work/gc/toolchain
llvm=$PWD/host-tools/toolchain-c33/work
export GOROOT="$sdk" GOTOOLCHAIN=local GOMAXPROCS=3
export GOCACHE="$PWD/go/work/gc/cache"
export GOOS=linux GOARCH=c33 CGO_ENABLED=0
export CC="\"$llvm/llvm-build/bin/clang\" --target=c33-unknown-linux-musl \"--sysroot=$llvm/llvm-sysroot\" -static"
"$sdk/bin/go" build -p=3 -o go/work/gc/hello.bin go/hello/main.go
"$sdk/bin/go" build -p=3 std
```

The test builds a package with `GOOS=linux GOARCH=c33 go build` and
assembles the C33 syscall and atomic primitives. A temporary bridge
hands their code to the C33 LLVM toolchain, producing
`go/work/gc/smoke/probe.bin`. Grifo boots the LLVM-built Linux image
and runs that executable. The test covers Go-to-Go calls, narrow
arguments, integer arithmetic, block copies, relocated globals,
syscall results and errno, memory mapping, the monotonic clock, and
atomics on 8-, 32-, and 64-bit values. The harness checks the
stack-guard branch and the atomic checks for nil and misaligned
pointers with distinct exit codes.

The same test boots three executables built by `go build` using the C33
runtime. One grows the stack recursively, builds a map of slices through
goroutines and channels, and checks it after garbage collection. The
existing `go/hello` program checks `fmt`, elapsed time, and a file round
trip. The standard-library workload checks SHA-256, reflection with large
arguments, nil-panic recovery, time64 file metadata, subprocesses, and HTTP
over a Unix socket. The WikiReader kernel enables Unix-domain networking.

Run Go's upstream package tests with the same kernel and root filesystem.
The runner needs `mke2fs` to put the Go sources and test fixtures on a
read-only image. It records build logs, serial logs, and a package result
table under `go/work/gc/package-tests/`. The pass total requires a Go test
pass verdict. Empty runs and commands that only list tests keep their
successful exit status and appear separately in the report.

```sh
go/gc/test-packages.py encoding/binary compress/lzw math/bits
go/gc/test-packages.py --build-only std vendor/golang.org/x/crypto/internal/poly1305
```

The runner uses Go's short-test mode by default. Use `-v` to record individual
test cases, `--run` to select test names, or `--batch-size 1` to boot a fresh
kernel for each package. Repeat `--test-arg=ARG` to pass package-specific flags
to the test binary.
Use `--fast-cpu` to speed up headless functional runs with approximate CPU and
SDRAM timing. The emulator can translate C33 blocks to ARM64 on Apple silicon.
With 256 MiB SDRAM and `--fast-uart` in both modes, serial runs of the same
emulator build and guest binaries took 62.3 vs 20.7 host seconds for
`internal/zstd` and 61.9 vs 19.6 for `crypto/hmac`. All reported case verdicts
matched.
[Emulator performance findings](../../emulator/README.md#functional-cpu-mode)
cover the execution changes and the benchmark setup.

Use `--fast-uart` for functional runs that produce a lot of console output.
The flag completes console transmission immediately. The default models
the hardware baud rate for timing comparisons. In serial A/B runs on the
same emulator binary, `internal/zstd` went from 64.9 to 59.6 host seconds
and `crypto/hmac` went from 55.9 to 52.0. All reported case verdicts matched.
The guest allows the Go test timeout plus 15 seconds for program
initialization and execution, so a stall before the test timer starts can't
stop the batch.
Use `--binaries-from` with a previous run directory to reuse its executables.
Use `--fixtures` with a matching source image to reuse that image. The runner
also exposes the SDK's timezone archive at `GOROOT/lib/time/zoneinfo.zip`
inside the guest. It cleans up the fixture image it creates for a run after
its emulator jobs exit.
For `go/types`, the runner builds the C33 `fmt` export archive and places
it in `GOROOT/pkg/linux_c33` with `GODEBUG=installgoroot=all` for that suite.
The examples can then import `fmt` directly from the archive.

Use `--emulator` to select a separate `wremu` build. A profile trained on
`encoding/json/internal/jsonwire` reduced wall time from 56.4 to 37.4 seconds
for `crypto/hmac` and from 87.2 to 45.2 seconds for `internal/zstd`. Each
comparison ran one serial pair with the same guest inputs and matching
case results. See the [emulator build instructions](../../emulator/README.md#optional-profile-guided-optimization).

For TCP and UDP tests, include `go/gc/testdata/inet.config` in the
kernel build fragment and pass that kernel with `--kernel`. The fragment
enables IPv4 and IPv6, and the runner brings up loopback before testing.

With a rebuilt emulator and C33 kernel, `--ram-mib 256`, `--ram-mib 1024`,
and `--ram-mib 2048` select larger boards for testing. The runner defaults to
32 MiB. Set `WR_LINUX_CONFIG_FRAGMENT` to the absolute path of
`go/gc/testdata/large-alloc.config` when building a kernel for suites that need
up to 128 MiB in a single contiguous mapping.

`go/gc/gen-syscall.sh` refreshes the checked-in Linux syscall declarations
from the C33 LLVM musl sysroot. It boots the Linux image under Grifo to
capture musl's errno and signal strings. The supported configuration uses
`CGO_ENABLED=0`. FIPS 140-3 mode requires a 32 MiB entropy scratch buffer,
so the port supports the default Go cryptography mode on the WikiReader.

The SDK builds applications on the host. On a WikiReader with 32 MiB of
SDRAM, a large executable can fail to load when a segment exceeds the
largest available contiguous allocation. Under Grifo, the C33 assembler
started and reported its version, while the C33 Go driver and linker hit
that allocation limit. The stripped Go compiler alone requires more than
32 MiB of mapped segments.

## Test status

The December 4, 2026 snapshot tracks 261 standard-library package suites
in Go's short mode on C33 Linux booted through Grifo. All 261 test binaries
cross-built with the rebuilt SDK. The package sweep primarily uses the
256 MiB Grifo profile and uses 1 GiB for suites with larger memory needs.
The audit has verified 228 of the 257 suites with runnable cases.

| Result | Packages |
| --- | ---: |
| Passed an unfiltered short-mode run | 216 |
| Verified across split runs | 12 |
| Attempted without a complete pass | 22 |
| Unverified in the package ledger | 7 |
| Zero runnable cases in this setup | 4 |

The split runs account for every listed top-level case in `compress/flate`,
`database/sql`, `encoding/json`, `fmt`, `go/parser`, `hash/maphash`,
`math/rand`, `math/rand/v2`, `net`, `net/http/httptest`, `os`, and `strconv`.
As usual in short mode, a passing suite can include skips. The per-package
ledger lives at `go/work/gc/stdlib-recheck/package-coverage.tsv`. The
per-case records and serial logs live under the Git-ignored
`go/work/gc/continued/case-inventories/` and `go/work/gc/package-tests/`.
The `go/doc/comment` run completed all 100 wrap groups. The `go/printer`
run passed with `--test-arg=-golden-timeout=60s`. Its two expression
fixtures took 12.78 and 10.15 guest seconds, above the default 10-second limit.

The two `net` runs cover all 310 entries from the C33 test driver. The
main run recorded 258 passes and 51 short-mode skips. The separate
`TestSplice` run passed all five 1 GiB transfer cases in about 1,652 guest
seconds. The dual-stack descriptor check waits for the losing dial to
finish closing its socket.

The 256 MiB retry passed `encoding/asn1` and `encoding/xml`. The ASN.1
encoder caches each tagged value's encoded length and reuses it when
building the surrounding value. Both nesting tests passed at their
original limits.

`io/fs` passed on 256 MiB after the glob change removed repeated syntax
scans for simple patterns. Its depth-limit regression took 3.76 guest
seconds. `encoding/pem` passed on 1 GiB, with its large regression taking
729 guest seconds.

`mime/multipart` passed on 256 MiB in 860 guest seconds. Writing part
headers directly reduced the metadata regression from 423 to 303 guest
seconds. The one-byte-at-a-time input test took 264 guest seconds.

`internal/copyright` passed on 256 MiB after the C33 source files gained
references to the Go license and the SDK build began installing that license.
The full source scan took 170 guest seconds.

The `time` suite loaded its timezone data from the SDK archive and reached
`TestStopResult`, where the three-minute and eight-minute suite deadlines
expired. The `sync` suite passed in 135 guest seconds on 256 MiB.

`net/http/internal` passed on 256 MiB. The one-byte chunk test reused its
input buffer across all 1,048,576 chunks and took 345 guest seconds.

`internal/dag` and `go/build` passed after the transitive closure began
visiting only edges present in the graph. The dependency check took 353
guest seconds. The preceding run reached its six-minute deadline while
still computing the closure.

`regexp/syntax` passed in 293 guest seconds after skipping case-fold scans
for ranges that already contain every foldable rune. `TestSimplify` passed
in 11 guest seconds, and the full `regexp` suite also passed.

`index/suffixarray` passed in 189 guest seconds on 256 MiB after the test
began checking suffix order from each first byte and the rank of its tail.
The 32-bit forced-allocation case passed in 11.31 guest seconds. The
previous run reached its five-minute deadline during that case.

`encoding/json` now reuses each depth fixture across its four decoding
targets. All 24 depth cases passed on 256 MiB in 323 guest seconds. The
full suite reached its six-minute deadline after completing 68 cases.
A second run of the same binary completed the remaining 52 cases in 104
guest seconds. The combined result was 119 passes and one short-mode skip.
`unique` passed on 256 MiB in 230 guest seconds.

`compress/flate` preserves the decompressor's inline Huffman storage across
reader resets and releases the previous stream's overflow tables. A native
small-stream reset benchmark went from about 226 to 62 ns/op on Apple M2.
Two runs of the same C33 binary on 1 GiB accounted for all 46 cases with
44 passes and two short-mode skips. The separate `compress/gzip` suite
reached its twelve-minute deadline.

`image/png` passed on 256 MiB in 341 guest seconds. The RGBA round-trip
test tiles one converted reference region for each repeating input.
The four reference images match the original per-pixel conversion byte
for byte. `crypto/internal/fips140/ecdsa` and
`crypto/internal/fips140/bigmod` passed in 248 and 95 guest seconds.

`internal/runtime/gc/scan` passed in 150 guest seconds with standard test
logging. `crypto/internal/fips140/mlkem` passed in 229 guest seconds after
its compression tests began computing the rounding references with
bounded integer division. A native comparison matched all 40,713 values
from the original rational references. The previous run reached its
six-minute deadline during `TestCompress`. The case passed in 0.62 guest
seconds with the integer reference.

The C33 assembler preserves distinct address pools for inlined closures
after the Go object writer strips their inline hashes. The rebuilt compiler
passed the `runtime/pprof` multithreaded CPU profiling case that previously
panicked. The `crypto/dsa` short suite passed in 22 guest seconds, with
three passes and two short-mode skips. The public `crypto/mlkem` suite
passed in 196 guest seconds, including all 100 iterations of its
accumulated test.

`reflect.Type.Field` returns a fresh index slice on C33. The regression
mutates one index and checks that a fresh lookup still returns the
original index. The full `reflect` short suite passed in 272 guest
seconds, with 215 passes and three skips.

`internal/trace` skips zero Dirac deltas in its mutator utilization
distribution. `TestMUDTracking` passed in 290 guest seconds. Split runs
account for 29 of the 30 cases. The legacy `TestTraceV1` fixtures still
need a complete run.

The in-memory HTTP/2 protocol tests use a P-256 certificate on C33.
With that fixture, `TestConfigServerSettings` took 12.45 guest seconds
and `TestConfigPingTimeoutServer` took 13.66, down from 20.91 and 21.68.
The native short suite passed, and the C33 run passed 69 cases before
its deadline.

`math/big` constructs its large decimal multiplication fixtures when
the relevant tests first request them. The previous C33 run reached
the startup watchdog while parsing a 70,000-digit fixture. The native
short suite passed, and the C33 retry reached `TestAddVV` before its
test deadline. Listing all 220 cases took 11 guest seconds, and the
first selected run accounted for 74 cases in 25 guest seconds.
Large right shifts in decimal conversion now use exact integer
multiplication by powers of five. On C33, `TestFloatAppendText` went
from 73.72 to 53.77 guest seconds. `TestFloatJSONEncoding` passed in
55.10 seconds after timing out in an earlier run.

The `crypto` assembly test filters files for `BYTE` and `WORD` before
checking individual lines. The C33 check went from 132.91 to 14.40 guest seconds.
The selected `crypto` run recorded eight passes and one short-mode
skip. `TestSignMessage` remains in the RSA group.

`go/types` passed its full short suite in 320 guest seconds, with 138
passes and 25 skips. The generated-source check, `TestGenerate`, took
176.52 seconds.

The sweep caught a C33 kernel user-pointer validation error, a C33
64-bit atomic alignment issue, and a file descriptor leak in the `os.Root`
test helper. Those fixes are in `5e627428`, `45b5ac98`, and `032b0728`.
The short-mode `math/rand/v2` permutation-distribution test passed after
440 guest seconds. Suite timeouts and boot overhead vary, so that timing
isn't a host wall-clock estimate for the rest of the sweep.

### Recent C33 results

- `crypto/ecdh` and `crypto/ecdsa` passed their complete short suites.
  The smaller P-384 and P-521 generator tables also let X.509's
  `TestParseECPrivateKey` finish in 86 guest seconds. ML-DSA's `TestSign`
  and `TestExternalMu` passed with the word-sized field reduction.
- `net/http`'s expect-continue test passed with a virtual clock. The
  HTTP/2 request-body race test passed all 100 iterations in 21 guest
  seconds after correcting the stream ID and avoiding stack formatting
  for goroutine checks on C33.
- `encoding/gob` passed `TestLargeMap` in 221 guest seconds on 1 GiB.
  `TestLargeSlice` is the only case still pending on the binary with the
  byte-array optimization.
- `encoding/json/jsontext` passed the full 10,000-level nesting test.
  `FuzzCoder` is its only remaining case. `image/jpeg` passed its full
  short suite natively. The sampled C33 transforms produced identical
  coefficients and ran 2.4 to 7.9 times as fast after reusing intermediate
  calculations. The full C33 `TestDCT` is still pending.
- The current `runtime` binary has 332 passes, 121 skips, and 66 pending
  cases. The newer `runtime/pprof` binary has 20 passes, 3 skips, and 24
  pending cases. `TestTracebackAll` is still pending after the run stopped.

### Open work

1. Run the lighter cases first with `--jobs 1` and one low-priority
   emulator. Use the binary recorded in the package's `resume.json`
   when continuing a split run. The current source fixture is
   `go/work/gc/continued/fixtures-0056.img`.
2. Continue `net/http` with its source fixtures and loopback enabled. The
   ledger at `go/work/gc/continued/net-http-current-cases.tsv` records 420
   passes, 6 skips, and 204 remaining cases. The current HTTP/2 binary
   has 85 passes, 1 skip, and 315 remaining cases.
3. Return to the CPU-heavy cases after the lighter batches, with the RSA
   suites last. Large Gob and gzip cases hit contiguous allocation
   failures on 256 MiB, so use the larger memory profile for those cases.
4. Verify an end-to-end `go build` inside the guest. The Go driver printed
   `go1.27.4 linux/c33` on the 1 GiB profile. Suites that require cgo also
   need cgo support, while the current runner uses `CGO_ENABLED=0`.
