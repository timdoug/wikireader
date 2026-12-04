#!/usr/bin/env python3
"""Cross-build upstream Go package tests and run them on C33 Linux through Grifo."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / "go/work/gc"
SDK = WORK / "toolchain"
GO = SDK / "bin/go"
IMAGE = ROOT / "linux/artifacts/llvm"
LLVM = ROOT / "host-tools/toolchain-c33/work"
CLANG = Path(os.environ.get("WR_GO_LLVM_BIN", LLVM / "llvm-build/bin")) / "clang"
SYSROOT = Path(os.environ.get("WR_GO_LLVM_SYSROOT", LLVM / "llvm-sysroot"))
TARGET = [CLANG, "--target=c33-unknown-linux-musl", f"--sysroot={SYSROOT}", "-static"]
TEST_STARTUP_GRACE = 15
ENV = {**os.environ, "GOROOT": str(SDK), "GOCACHE": str(WORK / "cache"),
       "GOTOOLCHAIN": "local", "GOWORK": "off", "GOFLAGS": "", "GOMAXPROCS": "1",
       "GOOS": "linux", "GOARCH": "c33", "CGO_ENABLED": "0",
       "CC": shlex.join(map(str, TARGET))}


def packages(patterns, options):
    output = subprocess.check_output([GO, "list", "-json", *options, *patterns], cwd=ROOT,
                                     env=ENV, text=True)
    decoder = json.JSONDecoder()
    while output := output.lstrip():
        pkg, end = decoder.raw_decode(output)
        if pkg.get("TestGoFiles") or pkg.get("XTestGoFiles"):
            yield pkg["ImportPath"]
        output = output[end:]


def compile_package(output, options, package):
    directory = output / "packages" / package
    directory.mkdir(parents=True, exist_ok=True)
    binary = directory / "test.bin"
    with (directory / "build.log").open("w") as log:
        rc = subprocess.run([GO, "test", *options, "-p=1", "-vet=off", "-c", "-ldflags=-s -w",
                             "-o", binary, package], cwd=ROOT, env=ENV,
                            stdout=log, stderr=subprocess.STDOUT).returncode
    return package, binary if rc == 0 and binary.is_file() else None


def make_fixtures(output, existing_image):
    helper = output / "mount.bin"
    watchdog = output / "watchdog.bin"
    for source, binary in [("mount-fixtures.c", helper), ("test-timeout.c", watchdog)]:
        subprocess.run([*TARGET, "-O2", "-Wall", "-Werror", ROOT / "go/gc/testdata" / source,
                        "-o", binary], check=True)
    fixtures = existing_image
    if fixtures is None:
        fixtures = output / "fixtures.img"
        subprocess.run(["mke2fs", "-q", "-F", "-t", "ext4", "-m", "0", "-O", "^has_journal",
                        "-d", SDK / "src", fixtures, "256M"], check=True)
    return helper, watchdog, fixtures


def run_batch(output, assets, index, batch, args, fmt_archive=None):
    directory = output / f"batch-{index:03}"
    directory.mkdir()
    helper, watchdog, fixtures = assets
    files = ["--file", f"mount.bin={helper}", "--file", f"watchdog.bin={watchdog}",
             "--file", f"fixtures.img={fixtures}",
             "--file", f"zoneinfo.zip={SDK / 'lib/time/zoneinfo.zip'}"]
    commands = []
    emulator_args = []
    if args.fast_cpu:
        emulator_args += ["--fast-cpu"]
    if args.fast_uart:
        emulator_args.append("--fast-uart")
    if args.ram_mib > 32:
        emulator_args += ["--ram-mib", str(args.ram_mib)]
        min_memory_kib = args.ram_mib * 960
        commands += ["read -r _ mem_kib _ </proc/meminfo",
                     'echo "GOTEST-MEMORY-KIB $mem_kib"',
                     f'[ "$mem_kib" -ge {min_memory_kib} ] || '
                     f'{{ echo "Kernel detected less than {args.ram_mib} MiB of SDRAM"; exit 1; }}']
    commands += ["mkdir -p /tmp/go/src /tmp/go/lib/time || exit 1",
                 "/mnt/sd/mount.bin /mnt/sd/fixtures.img /tmp/go/src || exit 1",
                 "ln -sf /mnt/sd/zoneinfo.zip /tmp/go/lib/time/zoneinfo.zip || exit 1",
                 "export GOROOT=/tmp/go"]
    flags = [f"-test.timeout={args.timeout}s"]
    if not args.full:
        flags.append("-test.short")
    if args.verbose:
        flags.append("-test.v")
    if args.run:
        flags += ["-test.run", args.run]
    if args.skip:
        flags += ["-test.skip", args.skip]
    flags.extend(args.test_arg)
    hard_timeout = args.timeout + TEST_STARTUP_GRACE
    for number, (package, binary) in enumerate(batch):
        name = f"p{number:03}.bin"
        files += ["--file", f"{name}={binary}"]
        if number:
            commands += ["sync", "echo 3 >/proc/sys/vm/drop_caches"]
        run_env = ""
        if package == "go/types" and fmt_archive is not None:
            # The examples import fmt through go/importer.
            files += ["--file", f"fmt.a={fmt_archive}"]
            commands += ["mkdir -p /tmp/go/pkg/linux_c33 || exit 1",
                         "ln -s /mnt/sd/fmt.a /tmp/go/pkg/linux_c33/fmt.a || exit 1"]
            run_env = 'GODEBUG="${GODEBUG:+$GODEBUG,}installgoroot=all" '
        # Like go test, give the test process /dev/null for stdin.
        commands += [f"echo {shlex.quote('GOTEST-BEGIN ' + package)}",
                     "read -r test_started _ </proc/uptime",
                     f"(cd {shlex.quote('/tmp/go/src/' + package)} && "
                     "exec < /dev/null && "
                     f"{run_env}/mnt/sd/watchdog.bin {hard_timeout} "
                     f"{shlex.join(['/mnt/sd/' + name, *flags])})",
                     "test_status=$?",
                     "read -r test_finished _ </proc/uptime",
                     'echo "GOTEST-ELAPSED $(( ${test_finished%%.*} - ${test_started%%.*} ))"',
                     f"echo {shlex.quote('GOTEST-END ' + package)}:$test_status"]
    script = directory / "tests.sh"
    script.write_text("\n".join(commands) + "\n")
    cycles = 4_000_000_000 + 60_000_000 * hard_timeout * len(batch)
    with (directory / "launcher.log").open("w") as log:
        subprocess.run([sys.executable, ROOT / "linux/ask-app.py", "--kernel", args.kernel,
                        "--rootfs", args.rootfs, "--cycles", str(cycles), "--output", directory,
                        "--emulator", args.emulator,
                        "--file", f"tests.sh={script}", *files, "sleep 1; sh /mnt/sd/tests.sh",
                        *(["--", *emulator_args] if emulator_args else [])],
                       cwd=ROOT, stdout=log, stderr=subprocess.STDOUT, check=False)
    serial = directory / "serial.log"
    transcript = serial.read_text(errors="replace") if serial.exists() else ""
    return directory, package_results(transcript)


def package_results(transcript):
    results = {}
    for section in transcript.split("\nGOTEST-BEGIN ")[1:]:
        package, _, log = section.partition("\n")
        match = re.search(rf"^GOTEST-END {re.escape(package)}:(\d+)$", log, re.M)
        if not match:
            results[package] = "INCOMPLETE"
            continue
        package_log = log[:match.start()]
        if match[1] == "0":
            if re.search(r"^\x16?testing: warning: no tests to run$", package_log, re.M):
                results[package] = "NO TESTS"
            elif re.search(r"^\x16?PASS$", package_log, re.M):
                results[package] = "PASS"
            else:
                results[package] = "NO TEST RESULT"
        else:
            guard_expired = match[1] == "124" and re.search(r"^GOTEST-WATCHDOG$", package_log, re.M)
            if guard_expired or "panic: test timed out" in package_log:
                results[package] = "TIMEOUT"
            elif re.search(r"nommu: Allocation .* failed|fatal error: out of memory|"
                           r"Out of memory: Killed process", package_log):
                results[package] = "OUT OF MEMORY"
            else:
                results[package] = f"FAIL ({match[1]})"
    return results


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("patterns", nargs="+", help="Go package patterns, for example std or encoding/...")
    parser.add_argument("--jobs", type=int, default=1, help="parallel builds or emulator instances")
    parser.add_argument("--batch-size", type=int, default=4, help="packages to run per boot")
    parser.add_argument("--timeout", type=int, default=45, help="guest seconds for Go's test timer")
    parser.add_argument("--run", help="pattern passed to -test.run")
    parser.add_argument("--skip", help="pattern passed to -test.skip")
    parser.add_argument("-v", "--verbose", action="store_true", help="log individual test cases")
    parser.add_argument("--test-arg", action="append", default=[], metavar="ARG",
                        help="pass an argument to every test binary (repeatable, use --test-arg=ARG)")
    parser.add_argument("--overlay", type=Path, help="Go source overlay used during the test build")
    parser.add_argument("--binaries-from", type=Path, metavar="RUN",
                        help="reuse the test binaries under a previous run's packages directory")
    parser.add_argument("--fixtures", type=Path, metavar="IMAGE", help="reuse a Go source fixture image")
    parser.add_argument("--kernel", type=Path, default=IMAGE / "linux.app")
    parser.add_argument("--rootfs", type=Path, default=IMAGE / "linux.img")
    parser.add_argument("--emulator", type=Path, default=ROOT / "emulator/wremu",
                        help="path to an alternate wremu executable")
    parser.add_argument("--fast-cpu", action="store_true",
                        help="run the emulator with functional CPU/SDRAM timing")
    parser.add_argument("--fast-uart", action="store_true",
                        help="disable the emulator's console output baud delays")
    parser.add_argument("--ram-mib", type=int, choices=[32, 256, 1024, 2048], default=32,
                        help="emulator SDRAM capacity (default 32)")
    parser.add_argument("--full", action="store_true", help="run without Go's short-test flag")
    parser.add_argument("--build-only", action="store_true", help="build the test binaries without booting")
    args = parser.parse_args()
    if args.jobs < 1 or not 1 <= args.batch_size <= 32 or args.timeout < 1:
        parser.error("use positive jobs and timeout values and a batch size between 1 and 32")
    options = [f"-overlay={args.overlay.resolve()}"] if args.overlay else []
    args.kernel = args.kernel.resolve()
    args.rootfs = args.rootfs.resolve()
    args.emulator = args.emulator.resolve()
    if args.binaries_from:
        args.binaries_from = args.binaries_from.resolve()
        if not (args.binaries_from / "packages").is_dir():
            parser.error("--binaries-from requires a run directory containing packages/")
    if args.fixtures:
        args.fixtures = args.fixtures.resolve()
        if not args.fixtures.is_file():
            parser.error("--fixtures requires a source fixture image file")
    selected = list(dict.fromkeys(packages(args.patterns, options)))
    if not selected:
        parser.error("the patterns selected no packages with tests")
    runs = WORK / "package-tests"
    runs.mkdir(parents=True, exist_ok=True)
    output = Path(tempfile.mkdtemp(prefix="run-", dir=runs))
    print(f"Test run in {output}", flush=True)

    with ExitStack() as cleanup:
        scratch = Path(cleanup.enter_context(tempfile.TemporaryDirectory(dir=output)))
        schedule = map
        if args.jobs > 1:
            pool = ThreadPoolExecutor(max_workers=args.jobs)
            cleanup.callback(pool.shutdown, cancel_futures=True)
            schedule = pool.map

        if args.binaries_from:
            binaries = args.binaries_from / "packages"
            builds = []
            for package in selected:
                binary = binaries / package / "test.bin"
                builds.append((package, binary if binary.is_file() else None))
        else:
            builds = list(schedule(lambda package: compile_package(output, options, package), selected))
        ready = [(package, binary) for package, binary in builds if binary is not None]
        failures = len(builds) - len(ready)
        for package, binary in builds:
            if binary is None:
                if args.binaries_from:
                    print(f"MISSING {package} ({binaries / package / 'test.bin'})")
                else:
                    print(f"BUILD FAILED {package} ({output / 'packages' / package / 'build.log'})")
        action = "Reused" if args.binaries_from else "Built"
        print(f"{action} {len(ready)} of {len(builds)} test packages", flush=True)
        if args.build_only or not ready:
            return int(failures != 0)

        fmt_archive = None
        if any(package == "go/types" for package, _ in ready):
            archive = subprocess.check_output(
                [GO, "list", "-p=1", *options, "-export", "-f", "{{.Export}}", "fmt"],
                cwd=ROOT, env=ENV, text=True,
            ).strip()
            fmt_archive = Path(archive)
            if not fmt_archive.is_file():
                raise FileNotFoundError(f"C33 fmt export archive: {archive!r}")
        fixtures = make_fixtures(scratch, args.fixtures)
        batches = [ready[i:i + args.batch_size] for i in range(0, len(ready), args.batch_size)]
        results_by_batch = schedule(lambda index, batch: run_batch(output, fixtures, index, batch, args, fmt_archive),
                                    range(len(batches)), batches)
        passed = 0
        without_results = 0
        with (output / "results.tsv").open("w", buffering=1) as report:
            for batch, (directory, results) in zip(batches, results_by_batch):
                for package, _ in batch:
                    status = results.get(package, "INCOMPLETE")
                    print(package, status, directory.name, sep="\t", file=report)
                    print(f"{status} {package} ({directory.name})", flush=True)
                    if status == "PASS":
                        passed += 1
                    elif status in {"NO TESTS", "NO TEST RESULT"}:
                        without_results += 1
                    else:
                        failures += 1
    print(f"{passed} of {len(builds)} test packages passed", flush=True)
    if without_results:
        print(f"{without_results} test packages produced no test result", flush=True)
    return int(failures != 0)


if __name__ == "__main__":
    sys.exit(main())
