#!/bin/sh
# Build the open firmware (bl616_dirtyjtag) and the open RAM flasher for the
# Tang Primer 20K Dock BL702, after fetch.sh. Every output lands in the work
# directory (default /tmp/bl702-fw, override with BL702_WORK):
#
#     out/dirtyjtag_bl702_flash.bin   flash image, boot header filled in
#     out/bl702_flasher_bl702.bin     RAM image for bl702_flash.py load
#
# The SDK is built for a GCC with picolibc as the default C library. Other
# riscv64-unknown-elf GCCs (Homebrew, distributions) default to newlib, so
# picolibc is built here with Meson for the rv32imafc/ilp32f multilib, and the
# SDK builds pass --specs=picolibc.specs.
#
# The SDK finishes each build with "combine", which runs the closed
# bflb_fw_post_proc binary; that step is skipped and tools/bl702_header.py
# writes the boot header instead. Both images are checked for calls into the
# mask ROM (tools/rom_refs.py).

set -e

here=$(cd "$(dirname "$0")" && pwd)
work=${BL702_WORK:-/tmp/bl702-fw}
jobs=${JOBS:-4}
cross=${CROSS_COMPILE:-riscv64-unknown-elf-}
# The SDK project.build writes its Kconfig input with $(file), which needs
# GNU Make 4; macOS ships 3.81 as make, Homebrew installs 4.x as gmake.
if [ -z "${GMAKE:-}" ]; then
	GMAKE=make
	command -v gmake >/dev/null 2>&1 && GMAKE=gmake
fi
case $("${GMAKE}" --version 2>/dev/null | head -1) in
"GNU Make "[4-9]*) ;;
*) echo "GNU Make 4 or newer is needed (Homebrew: brew install make, or set GMAKE)" >&2; exit 1 ;;
esac
MESON=${MESON:-meson}
command -v "${MESON}" >/dev/null 2>&1 ||
	{ echo "Meson is needed to build picolibc (brew install meson, or set MESON)" >&2; exit 1; }
export BL_SDK_BASE="${work}/bouffalo_sdk"
# __DATE__ and __TIME__ in the SDK banner follow the last commit of bl702/
# (of the repository before bl702/ has one), so a rebuild is byte-identical.
if [ -z "${SOURCE_DATE_EPOCH:-}" ]; then
	SOURCE_DATE_EPOCH=$(git -C "${here}" log -1 --format=%ct -- .)
	[ -n "${SOURCE_DATE_EPOCH}" ] || SOURCE_DATE_EPOCH=$(git -C "${here}" log -1 --format=%ct)
fi
export SOURCE_DATE_EPOCH

note() { printf '==> %s\n' "$*"; }

for tree in "${BL_SDK_BASE}" "${work}/picolibc"; do
	[ -d "${tree}" ] || { echo "${tree} is missing; run ${here}/fetch.sh" >&2; exit 1; }
done

note "building picolibc"
picolibc="${work}/build/picolibc"
if [ ! -f "${picolibc}/build/build.ninja" ]; then
	mkdir -p "${picolibc}"
	cat > "${picolibc}/cross.txt" <<EOF
[binaries]
c = ['${cross}gcc', '-nostdlib']
ar = '${cross}ar'
as = '${cross}as'
strip = '${cross}strip'
nm = '${cross}nm'

[host_machine]
system = 'unknown'
cpu_family = 'riscv32'
cpu = 'riscv'
endian = 'little'

[properties]
skip_sanity_check = true
EOF
	nice -n 19 "${MESON}" setup "${picolibc}/build" "${work}/picolibc" \
		--cross-file "${picolibc}/cross.txt" --buildtype=minsize \
		-Dmultilib-list=rv32imafc/ilp32f -Dpicocrt=false -Dsemihost=false -Dtests=false \
		-Dprefix="${picolibc}/install" -Dspecsdir="${picolibc}/install" >/dev/null
fi
nice -n 19 "${MESON}" install -C "${picolibc}/build" --quiet >/dev/null
# CMake starts CMAKE_<LANG>_FLAGS from these, and C links use CMAKE_C_FLAGS too.
CFLAGS="--specs=${picolibc}/install/picolibc.specs"
CXXFLAGS="${CFLAGS}"
ASMFLAGS="${CFLAGS}"
export CFLAGS CXXFLAGS ASMFLAGS

# The default goal of project.build ends with "combine"; run the steps before it.
sdk_build()
{
	src="$1" build="$2"
	shift 2
	nice -n 19 "${GMAKE}" -C "${src}" BUILD_DIR="${build}" CROSS_COMPILE="${cross}" "$@" cmake_cache
	nice -n 19 "${GMAKE}" -C "${build}" pre_build
	nice -n 19 "${GMAKE}" -C "${build}" -j"${jobs}"
	nice -n 19 "${GMAKE}" -C "${build}" post_build
}

mkdir -p "${work}/out"

note "building bl616_dirtyjtag"
sdk_build "${work}/bl616_dirtyjtag" "${work}/build/dirtyjtag" CHIP=bl702 BOARD=bl702dk
note "building the RAM flasher"
sdk_build "${here}/flasher" "${work}/build/flasher" BL702_WORK="${work}"

python3 -I "${here}/tools/bl702_header.py" --flash-cfg mx25l4006e --check-all \
	-o "${work}/out/dirtyjtag_bl702_flash.bin" \
	"${work}/build/dirtyjtag/build_out/bl616_dirtyjtag_bl702.bin"
cp "${work}/build/flasher/build_out/bl702_flasher_bl702.bin" "${work}/out/"

for elf in "${work}/build/dirtyjtag/build_out/bl616_dirtyjtag_bl702.elf" \
           "${work}/build/flasher/build_out/bl702_flasher_bl702.elf"; do
	refs=$(python3 -I "${here}/tools/rom_refs.py" "${elf}" 2>/dev/null)
	if [ -n "${refs}" ]; then
		echo "$(basename "${elf}") calls into the mask ROM:" >&2
		echo "${refs}" >&2
		exit 1
	fi
done

note "images in ${work}/out (no mask ROM calls):"
ls -l "${work}/out"
