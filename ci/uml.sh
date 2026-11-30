#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (C) 2026 Melowsyne Unipessoal Lda
#
# Build a User Mode Linux kernel from a kernel source tree, build OpenRevo
# against it and run the virtual test suite inside it.
#
# Needs no root and touches no real block device: UML is an ordinary process,
# its "disks" are files in a tmpfs inside the guest.
#
# usage: ci/uml.sh <kernel source dir> [build|test|all]
#
# Environment:
#   OPENREVO_CACHE   build cache (default: ~/.cache/openrevo)
#   UML_MEM          guest memory (default: 2G)
#   REVO_ONLY        comma separated test names: run only these
#   CC               compiler (default: gcc)
set -eu

src=$(cd "$1" && pwd)
what=${2:-all}
repo=$(cd "$(dirname "$0")/.." && pwd)
cache=${OPENREVO_CACHE:-$HOME/.cache/openrevo}
ver=$(basename "$src")
out=$cache/uml/$ver
mod=$cache/mod/$ver
jobs=$(nproc)
kmake="make -C $src O=$out ARCH=um CC=${CC:-gcc} -j$jobs"

build_kernel() {
	mkdir -p "$out"
	if [ ! -f "$out/.config" ]; then
		$kmake -s defconfig
		(cd "$out" && ARCH=um "$src/scripts/kconfig/merge_config.sh" \
			-m -O "$out" "$out/.config" "$repo/ci/uml.config" >/dev/null)
		$kmake -s olddefconfig
		# Options that silently vanish would hollow out the tests.
		for opt in KASAN PROVE_LOCKING KUNIT BLK_DEV_DM DM_FLAKEY \
			   BLK_DEV_LOOP SCSI_DEBUG MODULES HOSTFS; do
			grep -q "^CONFIG_$opt=" "$out/.config" || {
				echo "uml.sh: CONFIG_$opt did not survive olddefconfig" >&2
				exit 1
			}
		done
	fi
	$kmake -s
}

build_module() {
	# Out-of-tree copy: the source directory stays clean (and may be on a
	# file system without symlinks or exec bits).
	rm -rf "$mod"
	mkdir -p "$mod"
	cp -r "$repo/driver/." "$mod/"
	rm -f "$mod/compat/revo_compat_gen.h"
	make -s -C "$mod" KDIR="$out" KARGS="ARCH=um CC=${CC:-gcc}" W=1 2>&1 |
		tee "$mod/build.log"
	[ -f "$mod/openrevo.ko" ] || { echo "uml.sh: module build failed" >&2; exit 1; }
	if grep -qi 'warning' "$mod/build.log"; then
		echo "uml.sh: module build has warnings" >&2
		exit 1
	fi
	echo "== compat switches for $ver"
	grep REVO_HAVE "$mod/compat/revo_compat_gen.h"
}

run_tests() {
	log=$cache/uml/$ver.log
	# Root is the host file system, read-only. Everything the tests write
	# lives in tmpfs mounts made by the guest's init script.
	timeout "${UML_TIMEOUT:-1800}" "$out/linux" \
		mem="${UML_MEM:-2G}" rootfstype=hostfs rootflags=/ ro \
		con=null con0=null,fd:1 quiet loglevel=4 \
		scsi_debug.add_host=0 scsi_debug.dev_size_mb=16 \
		${REVO_ONLY:+REVO_ONLY="$REVO_ONLY"} \
		init=/bin/sh -- "$repo/tests/virtual/uml-init.sh" \
		"$repo" "$mod/openrevo.ko" \
		</dev/null 2>&1 | tee "$log" || true
	# The UML console ends lines with CR LF.
	grep -q 'OPENREVO-TESTS: PASS' "$log" || {
		echo "uml.sh: tests FAILED on $ver (log: $log)" >&2
		exit 1
	}
	echo "uml.sh: tests passed on $ver"
}

case $what in
build)	build_kernel; build_module ;;
test)	run_tests ;;
all)	build_kernel; build_module; run_tests ;;
*)	echo "usage: $0 <kernel source dir> [build|test|all]" >&2; exit 2 ;;
esac
