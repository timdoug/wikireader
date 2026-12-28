#!/bin/sh
# Build nextpnr-himbaechel for Gowin parts as a C33 Linux program, one
# static file for the KV260's extended core, in the wr-linux VM:
#
#   nextpnr-c33.sh [--native] [WORKDIR]
#
# WORKDIR, ~/wr-linux/nextpnr-c33 by default, receives the pinned sources,
# the object trees and the program, nextpnr-c33. --native also builds
# nextpnr-native with the VM's compiler and without fused multiply-add,
# whose routed output is the reference for the C33 program.
#
# Both read a chip database made elsewhere. The one of the OSS CAD Suite
# of README.md serves, with the --chipdb option. nextpnr also looks for a
# directory named share beside the program at startup.
# JOBS sets the parallel jobs (2).
set -eu

native=
[ "${1:-}" != --native ] || { native=1; shift; }
work=${1:-$HOME/wr-linux/nextpnr-c33}
cross=${C33_TOOLCHAIN_WORK:-$HOME/wr-linux/toolchain-gnu}/install/bin/c33mmu-linux-gnu-
root=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
revision=2b232794234460b7190afea2f6b5ccc167692471
boost=boost_1_90_0
eigen=eigen-3.4.0

mkdir -p "$work/share" "$work/cmake"
work=$(cd "$work" && pwd)
cd "$work"
if [ ! -d nextpnr ]; then
	git init -q nextpnr
	git -C nextpnr remote add origin https://github.com/YosysHQ/nextpnr
fi
if [ "$(git -C nextpnr rev-parse -q --verify HEAD || :)" != $revision ]; then
	git -C nextpnr fetch -q --depth 1 origin $revision
	git -C nextpnr checkout -q FETCH_HEAD
fi
if [ ! -d $boost ]; then
	"$root/host-tools/fetch-verified.sh" \
		https://archives.boost.io/release/1.90.0/source/$boost.tar.bz2 \
		$boost.tar.bz2 49551aff3b22cbc5c5a9ed3dbc92f0e23ea50a0f7325b0d198b705e8ee3fc305
	tar -xf $boost.tar.bz2 $boost/boost $boost/libs/program_options/src \
		$boost/libs/iostreams/src
	rm $boost.tar.bz2
fi
if [ ! -d $eigen ]; then
	"$root/host-tools/fetch-verified.sh" \
		https://gitlab.com/libeigen/eigen/-/archive/3.4.0/$eigen.tar.bz2 \
		$eigen.tar.bz2 b4c198460eba6f28d34894e3a5710998818515104d6e74e5cc331ce31e46e626
	tar -xf $eigen.tar.bz2
	rm $eigen.tar.bz2
fi

# Package files for the two libraries. nextpnr links Boost's
# program_options and the mapped files of iostreams.
cat > cmake/FindBoost.cmake <<X
set(Boost_FOUND TRUE)
if (NOT TARGET Boost::headers)
	add_library(Boost::headers INTERFACE IMPORTED)
	set_target_properties(Boost::headers PROPERTIES
		INTERFACE_INCLUDE_DIRECTORIES "$work/$boost")
endif()
set(Boost_INCLUDE_DIRS "$work/$boost")
set(Boost_LIBRARIES "\${CMAKE_BINARY_DIR}/libboost.a")
X
cat > cmake/Eigen3Config.cmake <<X
if (NOT TARGET Eigen3::Eigen)
	add_library(Eigen3::Eigen INTERFACE IMPORTED)
	set_target_properties(Eigen3::Eigen PROPERTIES
		INTERFACE_INCLUDE_DIRECTORIES "$work/$eigen")
endif()
X
cat > cmake/c33.cmake <<X
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR c33)
set(CMAKE_C_COMPILER ${cross}gcc)
set(CMAKE_CXX_COMPILER ${cross}g++)
X
# The database compiler of a native build, which this build does not run.
: > cmake/no-bba.cmake

# build NAME TOOL-PREFIX CXXFLAGS CMAKE-ARGUMENT...
build() {
	dir=$work/build-$1 tools=$2 flags=$3 out=$work/nextpnr-$1
	shift 3
	mkdir -p "$dir/boost"
	for f in "$boost"/libs/program_options/src/*.cpp \
		 "$boost"/libs/iostreams/src/file_descriptor.cpp \
		 "$boost"/libs/iostreams/src/mapped_file.cpp; do
		case $f in *winmain*) continue ;; esac
		"${tools}g++" -O2 -std=c++17 -w -I"$boost" -c \
			-o "$dir/boost/$(basename "$f" .cpp).o" "$f"
	done
	rm -f "$dir/libboost.a"
	"${tools}ar" rcs "$dir/libboost.a" "$dir"/boost/*.o
	cmake -S nextpnr -B "$dir" -DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_CXX_FLAGS_RELEASE="-O2 -w $flags" \
		-DCMAKE_MODULE_PATH="$work/cmake" -DEigen3_DIR="$work/cmake" \
		-DARCH=himbaechel -DHIMBAECHEL_UARCH=gowin \
		-DHIMBAECHEL_GOWIN_DEVICES= -DIMPORT_BBA_FILES="$work/cmake" \
		-DBUILD_PYTHON=OFF -DUSE_IPO=OFF -DEXTERNAL_CHIPDB=ON "$@"
	nice -n 19 cmake --build "$dir" --target nextpnr-himbaechel \
		-j"${JOBS:-2}"
	"${tools}strip" -o "$out" "$dir/nextpnr-himbaechel"
	echo "$out"
}

build c33 "$cross" "" -DCMAKE_TOOLCHAIN_FILE="$work/cmake/c33.cmake" \
	-DBBA_IMPORT="$work/cmake/no-bba.cmake" -DCMAKE_EXE_LINKER_FLAGS=-static
[ -z "$native" ] || build native "" -ffp-contract=off
