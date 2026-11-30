#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (C) 2026 Melowsyne Unipessoal Lda
#
# PID 1 of the User Mode Linux test guest (see ci/uml.sh). The root file
# system is the host's, mounted read-only through hostfs; everything written
# goes to tmpfs.
#
# usage (kernel command line): init=/bin/sh -- uml-init.sh <repo> <openrevo.ko>
repo=$1
module=$2

export PATH=/usr/sbin:/usr/bin:/sbin:/bin
export DM_DISABLE_UDEV=1
export PYTHONDONTWRITEBYTECODE=1

mount -t proc proc /proc
mount -t sysfs sysfs /sys
mountpoint -q /dev || mount -t devtmpfs devtmpfs /dev
mount -t tmpfs tmpfs /tmp
mount -t tmpfs tmpfs /run

echo "== OpenRevo virtual tests on $(uname -r) ($(uname -m))"
if python3 "$repo/tests/virtual/run.py" --module "$module" \
	--workdir /tmp/openrevo-test; then
	echo "OPENREVO-TESTS: PASS"
else
	echo "OPENREVO-TESTS: FAIL"
fi

sync
# RB_POWER_OFF: ends the UML process.
python3 -c 'import ctypes; ctypes.CDLL(None).reboot(0x4321fedc)'
