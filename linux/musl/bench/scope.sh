#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Build test objects for a C33 Linux ELF guest. Install the whole
# directory under /scope and run sh /scope/check [path-to-loader].
set -eu
src="$(cd "$(dirname "$0")" && pwd)/scope.c"
out=${1:?supply an output directory}
cc=${CC:-c33mmu-linux-musl-gcc}
mkdir -p "$out"
cd "$out"

build_lib() {
	"$cc" -Os -Wall -Werror -fPIC -shared -DPART="$1" \
		-Wl,--hash-style="$2",-soname,"$3" "$src" -o "$3"
}

set --
for n in $(seq 1 67); do
	build_lib "$n" gnu "$n.so"
	set -- "$@" "$n.so"
done
build_lib 90 gnu preload.so
build_lib 91 gnu late.so
mkdir -p mixed
(cd mixed && build_lib 15 sysv 15.so)

# A SysV library at position 15 ends the prefix early. With GNU hashes
# throughout, the last library lies beyond the loader's index.
"$cc" -O2 -Wall -Werror -Wl,--hash-style=gnu,--no-as-needed,-z,now \
	"$src" "$@" -o client
cat >check <<'EOF'
#!/bin/sh
set -e
cd /scope
for path in /scope /scope/mixed:/scope; do
	export LD_LIBRARY_PATH="$path"
	"${1:-/lib/ld-musl-c33mmu.so.1}" /scope/client 1
	LD_PRELOAD=/scope/preload.so "${1:-/lib/ld-musl-c33mmu.so.1}" /scope/client 90
done
EOF
