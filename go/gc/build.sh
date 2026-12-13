#!/bin/sh
# Build native host gc tools for the experimental Go 1.27.5 C33 target.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
work=$here/../work/gc
version=go1.27.5
bootstrap_root=${WR_GO_BOOTSTRAP_ROOT:-$(env -u GOROOT GOTOOLCHAIN=local go env GOROOT)}
bootstrap=$(cd "$bootstrap_root" && pwd)/bin/go
sdk=$work/toolchain
jobs=${JOBS:-3}

if [ "$(sed -n '1p' "$bootstrap_root/VERSION")" != "$version" ]; then
	echo "Set WR_GO_BOOTSTRAP_ROOT to a $version installation" >&2
	exit 1
fi
mkdir -p "$work"
if [ ! -e "$sdk/VERSION" ]; then
	seed=$(mktemp -d "$work/toolchain.XXXXXX")
	trap 'rm -rf "$seed"' EXIT
	cp -R "$bootstrap_root/." "$seed/"
	mv "$seed" "$sdk"
	trap - EXIT
fi

# Restore edited source files from the pinned installation before applying
# the patches, so changing a patch doesn't require a fresh copied GOROOT.
# A file a patch creates is absent from the installation and is removed, so
# the patch creates it again.
for patch in "$here"/patches/*.patch; do
	git apply --numstat "$patch" | cut -f3 | while IFS= read -r file; do
		if [ -e "$bootstrap_root/$file" ]; then
			cp "$bootstrap_root/$file" "$sdk/$file"
		else
			rm -f "$sdk/$file"
		fi
	done
done
for patch in "$here"/patches/*.patch; do
	(cd "$sdk" && patch -s -p1 < "$patch")
done
cp -R "$here/files/." "$sdk/"
cp "$here/LICENSE" "$sdk/LICENSE"

export GOROOT="$sdk" GOCACHE="$work/cache" GOTOOLCHAIN=local GOWORK=off
export GOMAXPROCS="$jobs"
export GOOS=$("$bootstrap" env GOHOSTOS)
export GOARCH=$("$bootstrap" env GOHOSTARCH)
export GOFLAGS="-p=$jobs"
generate() {
	(cd "$sdk/src/$1" && "$bootstrap" run "$2")
}
# The patched runtime uses goarch.IsC33, which only the generated zgoarch
# files define, so gengoarch is built against the unpatched installation.
mkdir -p "$work/gengoarch" "$work/bin"
cp "$sdk/src/internal/goarch/gengoarch.go" "$work/gengoarch/"
(cd "$work/gengoarch" && GOROOT="$bootstrap_root" "$bootstrap" build \
	-o "$work/bin/gengoarch" gengoarch.go)
(cd "$sdk/src/internal/goarch" && "$work/bin/gengoarch")
generate cmd/compile/internal/typecheck mkbuiltin.go
generate cmd/compile/internal/ssa/_gen .

mkdir -p "$work/bin"
for tool in compile asm link cgo go c33export; do
	"$bootstrap" build -o "$work/bin/$tool" "cmd/$tool"
done
tooldir=$("$bootstrap" env GOTOOLDIR)
for tool in compile asm link cgo; do
	install -m755 "$work/bin/$tool" "$tooldir/$tool"
done
install -m755 "$work/bin/go" "$sdk/bin/go"
echo "==> $sdk ($version with C33 build, compile, asm and link tools)"
