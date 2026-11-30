#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (C) 2026 Melowsyne Unipessoal Lda
#
# Build OpenRevo against every kernel of the support window and run the
# virtual tests on each (User Mode Linux, no root).
#
# usage: ci/matrix.sh [version ...]
#
# Default: the mandatory kernels from OCZ_PLAN.md section 11 plus mainline
# as an early warning that is allowed to fail.
set -u

here=$(cd "$(dirname "$0")" && pwd)
[ $# -gt 0 ] || set -- lts:6.12 lts:6.18 lts:7.0 lts:7.3 mainline

# Userspace tests first (layout library, tools): cheap, no kernel needed.
status=0
if make -s -C "$here/.." check; then
	summary="
userspace tests: PASS"
else
	summary="
userspace tests: FAIL"
	status=1
fi
for want in "$@"; do
	src=$(sh "$here/fetch-kernel.sh" "$want") || { status=1; continue; }
	if sh "$here/uml.sh" "$src" all; then
		result=PASS
	elif [ "$want" = mainline ]; then
		result="FAIL (early warning, not mandatory)"
	else
		result=FAIL
		status=1
	fi
	summary="$summary
$(basename "$src"): $result"
done
echo "== matrix$summary"
exit $status
