#!/bin/sh
# Fetch the pinned upstream kernel, musl, glibc, Buildroot and TinyCC onto the VM's
# native filesystem, and make each its revision plus this repository's work.
set -eu

if [ "$(uname -s)" != Linux ]; then
	echo "fetch.sh must run inside the wr-linux VM" >&2
	exit 1
fi

here=$(cd "$(dirname "$0")" && pwd)
work=${WR_LINUX_WORK:-${HOME}/wr-linux}
src=${work}/linux-src
musl_src=${work}/musl
glibc_src=${work}/glibc
buildroot_src=${work}/buildroot
tinycc_src=${work}/tinycc
pcc_src=${work}/pcc

set -- $(sed -e 's/#.*//' "${here}/revisions" | awk '$1 == "linux" { print $2, $3 }')
url=$1
revision=$2

if [ ! -d "${src}/.git" ]; then
	mkdir -p "${work}"
	git clone --depth=1 --branch="${revision}" "${url}" "${src}"
else
	git -C "${src}" fetch --depth=1 origin "${revision}"
	git -C "${src}" checkout --force --detach FETCH_HEAD
fi


set -- $(sed -e 's/#.*//' "${here}/revisions" | awk '$1 == "musl" { print $2, $3 }')
musl_url=$1
musl_revision=$2

# musl is pinned to a commit, which git clone --branch cannot name.
if [ ! -d "${musl_src}/.git" ]; then
	git init -q "${musl_src}"
	git -C "${musl_src}" remote add origin "${musl_url}"
fi
git -C "${musl_src}" fetch --depth=1 origin "${musl_revision}"
git -C "${musl_src}" checkout --force --detach FETCH_HEAD


set -- $(sed -e 's/#.*//' "${here}/revisions" | awk '$1 == "glibc" { print $2, $3 }')
glibc_url=$1
glibc_revision=$2

# glibc is pinned to a commit of its release branch.
if [ ! -d "${glibc_src}/.git" ]; then
	git init -q "${glibc_src}"
	git -C "${glibc_src}" remote add origin "${glibc_url}"
fi
git -C "${glibc_src}" fetch --depth=1 origin "${glibc_revision}"
git -C "${glibc_src}" checkout --force --detach FETCH_HEAD

set -- $(sed -e 's/#.*//' "${here}/revisions" | awk '$1 == "buildroot" { print $2, $3 }')
buildroot_url=$1
buildroot_revision=$2

# Buildroot is pinned to a commit of its master branch.
if [ ! -d "${buildroot_src}/.git" ]; then
	git init -q "${buildroot_src}"
	git -C "${buildroot_src}" remote add origin "${buildroot_url}"
fi
git -C "${buildroot_src}" fetch --depth=1 origin "${buildroot_revision}"
git -C "${buildroot_src}" checkout --force --detach FETCH_HEAD

# TinyCC is pinned with its C33 port, which NuttX shares, in ../tinycc.
set -- $(sed -e 's/#.*//' "${here}/../tinycc/revision" | awk '$1 == "tinycc" { print $2, $3 }')
tinycc_url=$1
tinycc_revision=$2

# repo.or.cz serves branches, not commits by hash: fetch them all (TinyCC
# is small) and check the commit out.
if [ ! -d "${tinycc_src}/.git" ]; then
	git clone -q "${tinycc_url}" "${tinycc_src}"
else
	git -C "${tinycc_src}" fetch -q origin
fi
git -C "${tinycc_src}" checkout -q --force --detach "${tinycc_revision}"

# PCC is pinned with its C33 port in ../pcc.
set -- $(sed -e 's/#.*//' "${here}/../pcc/revision" | awk '$1 == "pcc" { print $2, $3 }')
pcc_url=$1
pcc_revision=$2
if [ ! -d "${pcc_src}/.git" ]; then
	git clone -q "${pcc_url}" "${pcc_src}"
else
	# The pin can name a new home: PCC moved off its CVS mirror.
	git -C "${pcc_src}" remote set-url origin "${pcc_url}"
	git -C "${pcc_src}" fetch -q origin
fi
git -C "${pcc_src}" checkout -q --force --detach "${pcc_revision}"

# Each tree becomes exactly its revision plus this repository's patches and
# overlay; builds do the same before they read a tree.
"${here}/sync-trees.sh" linux musl glibc buildroot tinycc pcc
