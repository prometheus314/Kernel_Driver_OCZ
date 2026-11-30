#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (C) 2026 Melowsyne Unipessoal Lda
#
# Download and unpack one kernel release; prints the source directory.
#
# usage: ci/fetch-kernel.sh <version>     e.g. 6.12.119, 7.0.14, 7.4-rc4
#        ci/fetch-kernel.sh lts:6.12      newest release of a stable series
#        ci/fetch-kernel.sh mainline      newest mainline release candidate
set -eu

want=$1
cache=${OPENREVO_CACHE:-$HOME/.cache/openrevo}
mkdir -p "$cache/dl" "$cache/src"

releases() {
	curl -fsS https://www.kernel.org/releases.json
}

case $want in
lts:*)
	series=${want#lts:}
	want=$(releases | python3 -c '
import json, sys
series = sys.argv[1]
vers = [r["version"] for r in json.load(sys.stdin)["releases"]
        if r["version"] == series or r["version"].startswith(series + ".")]
print(vers[0] if vers else "")' "$series")
	[ -n "$want" ] || { echo "no current release in series $series" >&2; exit 1; }
	;;
mainline)
	want=$(releases | python3 -c '
import json, sys
print([r["version"] for r in json.load(sys.stdin)["releases"]
       if r["moniker"] == "mainline"][0])')
	;;
esac

dir=$cache/src/linux-$want
if [ ! -d "$dir" ]; then
	case $want in
	*-rc*)	url=https://git.kernel.org/torvalds/t/linux-$want.tar.gz ;;
	*)	url=https://cdn.kernel.org/pub/linux/kernel/v${want%%.*}.x/linux-$want.tar.xz ;;
	esac
	file=$cache/dl/${url##*/}
	[ -s "$file" ] || curl -fsSL -o "$file" "$url"
	tar -C "$cache/src" -xf "$file"
fi
echo "$dir"
