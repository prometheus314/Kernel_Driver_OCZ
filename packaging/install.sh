#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (C) 2026 Melowsyne Unipessoal Lda
#
# Install OpenRevo permanently: DKMS module, tools, systemd unit.
#
#   sudo sh packaging/install.sh             install or update
#   sudo sh packaging/install.sh --udev      also install the optional udev rules
#   sudo sh packaging/install.sh --uninstall remove everything again
#
# Installing does not load the module, does not enable the unit and does not
# touch any disk. /etc/openrevo is kept on --uninstall.
set -eu

top=$(cd "$(dirname "$0")/.." && pwd)
ver=$(sed -n 's/^PACKAGE_VERSION="\(.*\)"/\1/p' "$top/packaging/dkms.conf")
src=/usr/src/openrevo-$ver
sbin=/usr/local/sbin
unit=/etc/systemd/system/openrevo.service
rules=/etc/udev/rules.d/99-openrevo.rules
storage_rules=/etc/udev/rules.d/60-openrevo-storage.rules
tools="revoctl revo-inventory revo-verify-read"

[ "$(id -u)" = 0 ] || { echo "run as root (sudo sh $0)" >&2; exit 1; }
[ -n "$ver" ] || { echo "no version in dkms.conf" >&2; exit 1; }

registered() { dkms status 2>/dev/null | grep -q "^openrevo/$1[,:]"; }

if [ "${1:-}" = "--uninstall" ]; then
	if systemctl is-active --quiet openrevo.service 2>/dev/null; then
		echo "openrevo.service is active: unmount the arrays and run" >&2
		echo "'systemctl stop openrevo.service' first" >&2
		exit 1
	fi
	systemctl disable openrevo.service 2>/dev/null || true
	rm -f "$unit" "$rules" "$storage_rules"
	systemctl daemon-reload
	udevadm control --reload
	for v in $(dkms status 2>/dev/null | sed -n 's|^openrevo/\([^,:]*\).*|\1|p' | sort -u); do
		dkms remove "openrevo/$v" --all
		rm -rf "/usr/src/openrevo-$v"
	done
	for t in $tools; do rm -f "$sbin/$t"; done
	echo "removed. A loaded module stays loaded until 'rmmod openrevo';"
	echo "/etc/openrevo was kept."
	exit 0
fi

command -v dkms >/dev/null || { echo "dkms is missing: apt install dkms" >&2; exit 1; }
[ -d "/lib/modules/$(uname -r)/build" ] || {
	echo "kernel headers are missing: apt install linux-headers-$(uname -r)" >&2
	exit 1
}

# Module source. A registered copy of the same version is replaced.
if registered "$ver"; then
	dkms remove "openrevo/$ver" --all
fi
rm -rf "$src"
mkdir -p "$src"
cp -r "$top/driver/." "$src/"
cp "$top/packaging/dkms.conf" "$src/"
chmod -R u=rwX,go=rX "$src"
chown -R root:root "$src"

dkms add "openrevo/$ver"
dkms build "openrevo/$ver"
dkms install "openrevo/$ver"

for t in $tools; do
	install -m 0755 -o root -g root "$top/tools/$t" "$sbin/$t"
done
install -m 0644 -o root -g root "$top/packaging/openrevo.service" "$unit"
# Needed, not optional: without it an array gets no /dev/disk/by-uuid link.
install -m 0644 -o root -g root "$top/packaging/60-openrevo-storage.rules" "$storage_rules"
if [ "${1:-}" = "--udev" ]; then
	install -m 0644 -o root -g root "$top/packaging/99-openrevo.rules" "$rules"
fi
udevadm control --reload
# Arrays that are up already get their links now.
udevadm trigger --action=change --subsystem-match=block --sysname-match='revo*' || true
udevadm settle --timeout=10 || true
systemctl daemon-reload

cat <<MSG

OpenRevo $ver is installed for kernel $(uname -r); DKMS rebuilds it for new
kernels. Nothing was loaded or enabled.

  modinfo openrevo | head -3          the installed module
  sudo modprobe openrevo              load it (does not scan)
  sudo revoctl scan                   claim the members, show the arrays

Start at boot (optional):
  sudo revoctl autostart revo0 rw     remember this array, by its UUID
  sudo systemctl enable openrevo.service
  and for a file system one line in /etc/fstab:
  UUID=<fs uuid>  /mnt/revo  ext4  nofail,x-systemd.requires=openrevo.service  0  2
MSG
