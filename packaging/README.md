# Permanent installation: DKMS, tools, systemd

Status as of 2026-11-25: files written; the DKMS build has been trial-run
without root against Ubuntu 7.0.0-44, `revoctl up/down/autostart` tested
against a simulated sysfs. Installed on the target system (DKMS builds and
signs, `modprobe` loads 0.6.0), `openrevo.service` started by hand
(array `ACTIVE`), fstab entry mounted, checksums match.

Reboot test on 2026-11-25: on the first attempt the array came up, but the
file system did not (missing `by-uuid` link, see udev rule below).
With `60-openrevo-storage.rules` on the second reboot: unit finished after
2.3 s, `fsck` and mounting of `/mnt/revo` automatic, no
kernel warning. **A kernel update with a DKMS rebuild is still pending.**

On loading, the kernel log shows "module verification failed": DKMS signs
with the local MOK, which is not enrolled in the firmware keyring on the
test system. Without Secure Boot this has no consequences; with Secure Boot
the MOK would have to be enrolled first (`mokutil --import`).

## Installing

```bash
sudo sh packaging/install.sh            # install or update
sudo sh packaging/install.sh --udev     # additionally the udev rules
sudo sh packaging/install.sh --uninstall
```

Equivalent from the top-level directory: `sudo make install`,
`sudo make install-udev`, `sudo make uninstall`.

The script

- copies `driver/` to `/usr/src/openrevo-<version>` and registers, builds
  and installs the module with DKMS (it is rebuilt on kernel updates),
- puts `revoctl`, `revo-inventory` and `revo-verify-read` into
  `/usr/local/sbin`,
- installs `openrevo.service` into `/etc/systemd/system`,
- installs `60-openrevo-storage.rules` into `/etc/udev/rules.d`. This
  rule is required: systemd creates `/dev/disk/by-uuid` and `by-label` links
  only for a fixed list of device names, and `revo*` is not among them.
  Without the rule an fstab entry with `UUID=` waits 90 s for its device at
  boot and then gives up (this happened in the first reboot test). The
  rule additionally creates `/dev/disk/by-id/openrevo-<array UUID>`.

It does not load the module, does not enable the unit and does not touch any
storage device. There is still no `MODULE_DEVICE_TABLE`: without the unit
nothing loads by itself.

Secure Boot: DKMS signs with the enrolled MOK. Do not switch off Secure Boot
wholesale. (On the test system Secure Boot is off.)

## Start at boot (optional, must be enabled explicitly)

```bash
sudo modprobe openrevo && sudo revoctl scan
sudo revoctl autostart revo0 rw         # or ro; off removes the entry
sudo systemctl enable openrevo.service
```

`autostart` enters the **array UUID** in `/etc/openrevo/arrays.conf`
(not the name `revo0`, which can change). `openrevo.service` calls
`revoctl up` on start:

- load the module, scan and wait up to 60 s until all configured arrays
  are completely present (the members only appear a few seconds after
  mvsas);
- switch configured arrays marked `rw` to writable, everything else stays
  write-protected;
- **never initialise or repair:** if an array is missing or locked, the
  unit fails and states the reason
  (`systemctl status openrevo`, `revoctl status`).

Without `/etc/openrevo/arrays.conf` the unit does nothing. On stop it calls
`revoctl down` (set write-protected, release the members); this
fails as long as a file system is mounted.

### Mounting the file system

One line in `/etc/fstab`, with the UUID of the file system (`blkid /dev/revo0`):

```
UUID=<fs-uuid>  /mnt/revo  ext4  nofail,x-systemd.requires=openrevo.service  0  2
```

`x-systemd.requires` takes care of the ordering (mount after the unit,
unmount before it stops). `nofail` prevents the machine from hanging at
boot if the card is missing or the array is locked.

## udev (optional)

`99-openrevo.rules` hides the members in UDisks and triggers a
rescan when a member appears late and the module is already
loaded. Purely UI protection; the protection against mounting is the kernel
claim.
