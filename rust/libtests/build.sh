#!/bin/sh
# Build the test suites of core and alloc for C33 Linux, alloc in the parts
# split.py writes, and list the programs in target/TARGET/tests.txt, where
# run.py finds them.  The programs are dynamically linked and use long
# calls: a part is over 2 MB of text, past a short call's reach, and the
# precompiled musl and libgcc are reached through the PLT.
#
#   WR_RUST_BACKEND=llvm-mmu libtests/build.sh
#
# builds them for Linux on the extended core with the c33-llvm toolchain, as
# static PIEs.
set -e

HERE=$(cd "$(dirname "$0")" && pwd)
RUST="${HERE}/.."
export RUSTUP_HOME="${RUST}/work/rustup"
export CARGO_HOME="${RUST}/work/cargo"
export PATH="${CARGO_HOME}/bin:${RUST}/../host-tools/toolchain-c33/work/install/bin:${PATH}"
case ${WR_RUST_BACKEND:-gcc} in
gcc)
	TOOLCHAIN=c33
	TARGET=c33-unknown-linux-musl
	export RUSTFLAGS="-Cllvm-args=-mlong-calls -Ctarget-feature=-crt-static"
	set --
	;;
llvm-mmu)
	TOOLCHAIN=c33-llvm
	TARGET=c33mmu-unknown-linux-musl
	HERE=$RUST
	. "$RUST/llvm-linux-env.sh"
	HERE=$RUST/libtests
	export RUSTFLAGS="$LLVM_RUSTFLAGS"
	set -- --target "$TARGET" \
		--config 'unstable.build-std-features=["panic-unwind", "system-llvm-libunwind"]'
	;;
*)
	echo "WR_RUST_BACKEND must be gcc or llvm-mmu" >&2
	exit 1
	;;
esac

cd "${HERE}"
python3 split.py > /dev/null
mkdir -p "target/$TARGET"
cargo "+$TOOLCHAIN" test --release --no-run \
	--message-format=json-render-diagnostics "$@" >target/artifacts.jsonl
python3 - "target/$TARGET/tests.txt" <<'PY'
import json
import sys

with open("target/artifacts.jsonl") as artifacts, open(sys.argv[1], "w") as tests:
    for line in artifacts:
        message = json.loads(line)
        if message.get("executable") and message["profile"]["test"]:
            package = message["manifest_path"].split("/")[-2]
            name = package if package != "core" else f"core-{message['target']['name']}"
            print(name, message["executable"], file=tests)
PY
