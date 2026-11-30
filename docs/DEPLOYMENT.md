# Deployment: installing, creating the drive, autostart, operation

Prerequisites and building: [INSTALL.md](INSTALL.md). Background
(principles, states, sysfs interface, limitations):
[OPERATION.md](OPERATION.md). The files in `packaging/` in detail:
[packaging/README.md](../packaging/README.md).

## Permanent installation (DKMS)

```bash
sudo sh packaging/install.sh
```

The script

- copies the driver to `/usr/src/openrevo-<Version>` and builds and
  installs it with **DKMS**. DKMS rebuilds the module automatically on
  every kernel update;
- puts `revoctl`, `revo-inventory` and `revo-verify-read` into
  `/usr/local/sbin` (after that they can be called without
  `python3 tools/…`);
- installs the systemd unit `openrevo.service` (still disabled);
- installs the udev rule `60-openrevo-storage.rules`. It is needed so
  that `/dev/disk/by-uuid/…` is created for the drive – without it the
  fstab entry from the autostart section does not work.

It does not load the module, does not enable anything and does not touch
any SSD. Check:

```bash
modinfo openrevo | head -3
dkms status | grep openrevo
```

After a change to the source code simply run
`sudo sh packaging/install.sh` again.

### Secure Boot

DKMS signs the module with the local MOK key. If Secure Boot is enabled,
this key must be enrolled in the firmware (`mokutil --import`), otherwise
the kernel does not load the module. With Secure Boot disabled the
installation is sufficient; the kernel message
"module verification failed" then has no consequences. (Not tested with
Secure Boot.)

## Creating the drive

Once only. Prerequisite: signatures checked
([INSTALL.md](INSTALL.md#before-first-use-what-is-on-the-card)),
module installed.

```bash
sudo modprobe openrevo
sudo revoctl scan
```

Expected output with empty SSDs:

```
revo0  VALIDATED  [pci-0000:06:00.0]
  reason: no OpenRevo layout, explicit initialisation required
  member 0: sda    port 0  111.8 GiB  metadata none/none
  …
```

Now initialise. This is the first step that writes to the SSDs (two
4 KiB blocks each, at 4 KiB and 512 KiB):

```bash
sudo revoctl init revo0 --backup-dir ~/revo-backup --chunk-kib 512
```

- `--backup-dir` is mandatory: beforehand, the first MiB of every SSD is
  saved there. Use a directory that is **not** on the card.
- `--chunk-kib 512` is recommended for the RevoDrive 3 X2 (965 MiB/s
  sequential instead of 526 MiB/s with the default value 128). The chunk
  size can later only be changed by destroying and recreating the drive.
- For confirmation, the displayed topology ID (e.g. `pci-0000:06:00.0`)
  has to be typed in.

After that `/dev/revo0` exists, initially **write-protected**:

```bash
revoctl status          # revo0  READ_ONLY …  metadata ok/ok
sudo revoctl rw revo0   # allow writing → ACTIVE
```

Create a file system and mount it:

```bash
sudo mkfs.ext4 -L revo /dev/revo0
sudo mkdir -p /mnt/revo
sudo mount /dev/revo0 /mnt/revo
sudo chown $USER: /mnt/revo        # so that your own user may write
```

### States

| State | Meaning | `/dev/revoN` |
|---|---|---|
| `VALIDATED` | card complete, SSDs claimed, no OpenRevo drive yet | – |
| `LOCKED` | something is wrong (SSD missing, metadata contradictory); cause in `reason` | – |
| `READ_ONLY` | drive present, every write access is rejected | yes |
| `ACTIVE` | drive present, writing allowed | yes |
| `FAILED` | an SSD has dropped out; the drive is removed | is removed |

In `VALIDATED` and `LOCKED` the SSDs deliberately stay claimed, so that
nobody uses a part of the set on its own.

## Autostart on every reboot

Without the following steps nothing loads by itself after a reboot –
that is intentional. Enable three things:

**a) Register the drive for autostart**

```bash
sudo revoctl autostart revo0 rw
```

This writes the **UUID of the array** (not the name `revo0`) to
`/etc/openrevo/arrays.conf`. `rw` means: switch to writing at startup;
`ro` would leave it write-protected, `off` removes the entry.

**b) Enable the unit**

```bash
sudo systemctl enable --now openrevo.service
systemctl status openrevo.service --no-pager | head -8
```

Expected: `active (exited)` and the line `revo0: ACTIVE (array …)`.

**c) Add the file system to `/etc/fstab`**

Determine the UUID of the file system and append a line:

```bash
sudo blkid -s UUID -o value /dev/revo0
```

```
UUID=<this-uuid>  /mnt/revo  ext4  nofail,x-systemd.requires=openrevo.service  0  2
```

Both options are important:

- `x-systemd.requires=openrevo.service` – bring up the drive first, then
  mount; on shutdown unmount first, then release.
- `nofail` – if the card is missing or the drive is locked, the machine
  still starts normally; only `/mnt/revo` stays empty. Without `nofail`
  the machine would in this case get stuck in emergency mode while
  booting.

Then test without rebooting:

```bash
sudo systemctl daemon-reload
sudo umount /mnt/revo && sudo mount /mnt/revo && findmnt /mnt/revo
```

**Check after a reboot:**

```bash
systemctl status openrevo.service --no-pager | head -8
revoctl status
findmnt /mnt/revo
```

### What happens at boot

1. `openrevo.service` loads the module and looks for the card. The SSDs
   only appear a few seconds after `mvsas`; the unit waits up to
   60 seconds for the registered arrays.
2. Registered arrays with `rw` are switched to writing.
3. systemd checks the file system (`fsck`) and mounts it.

The unit **never initialises and never repairs**. If an array is missing
or locked, it fails and states the cause:

```bash
journalctl -b -u openrevo.service --no-pager
revoctl status
```

### After a kernel update

DKMS builds the module for the new kernel automatically. After rebooting
into the new kernel, run the same three check commands as above, plus
`dkms status | grep openrevo`. If the new kernel is not listed there,
`sudo dkms autoinstall` or running `sudo sh packaging/install.sh` again
helps. (A kernel update has not yet been tried with this installation.)

## No suspend

**Do not suspend the machine with this card.**

The kernel driver `mvsas` has no support for suspend/resume. In the test
(30 seconds of suspend-to-RAM) everything looked normal after wake-up;
the first read access to one of the SSDs then froze the machine
completely. Only a hard reset helped. Had the drive been mounted at that
point, unwritten data would have been lost.

This is due to the card and `mvsas`, not to OpenRevo, and applies equally
to mdadm or direct access to the SSDs. Hibernate has not been tested and
is to be regarded as unsafe for the same reason.

Disable suspend system-wide:

```bash
sudo systemctl mask sleep.target suspend.target hibernate.target \
  hybrid-sleep.target suspend-then-hibernate.target
```

After that neither the menu nor any automatic power saving can put the
machine to sleep. Check: `systemctl is-enabled suspend.target` reports
`masked`. Undo with `unmask` instead of `mask` – but only when the card
has been removed from the machine. Turning off the screen and shutting
down are harmless.

## Safe use

### Data

- **Backup.** The drive is a stripe set without redundancy. A defect of
  a single SSD, a card failure or a bug in this (young) driver costs all
  data. Suitable for data that can be obtained again or is backed up
  regularly.
- **Keep an eye on SMART.** The SSDs are visible individually:
  `sudo smartctl -x /dev/sda` (likewise the others). There are no
  aggregated values for `revo0`. The RevoDrive SSDs are old; take rising
  error counters seriously.
- **No TRIM.** The drive does not advertise DISCARD; `fstrim` and the
  mount option `discard` have no effect.

### Leave the members alone

- Never write directly to `sda`…`sdd`, partition them or create another
  RAID on them. The kernel protects the SSDs against mounting and
  against other exclusive users, but **not** against a `dd` or `wipefs`
  by root.
- The names `sdX` are not stable. Before every command that addresses a
  single SSD, check with `revo-inventory` which devices belong to the
  card.
- Address the drive via `/dev/revo0`, `/dev/disk/by-uuid/…` or
  `/dev/disk/by-id/openrevo-<Array-UUID>`.
- Do not blacklist and do not unload `mvsas`, and do not detach the card
  via sysfs (`unbind`, `remove`) while the drive is in use.

### In operation

- **Shutting down and rebooting** are uncritical: systemd unmounts,
  releases the drive and then terminates.
- **Power failure or crash:** The file system journal handles this as
  with any disk; `fsck` runs at the next start. The SSDs have a volatile
  write cache – whatever was not confirmed with `sync` or by the journal
  may be missing. (Power failure has not been tested specifically.)
- **Tearing down by hand** always in this order:

  ```bash
  sudo umount /mnt/revo
  sudo systemctl stop openrevo.service     # or: revoctl ro revo0 && revoctl release revo0
  ```

  As long as something is mounted or open, the driver refuses the switch
  and the release ("device is in use").
- **`iostat` shows zeros for `revo0`.** For speed reasons the driver
  keeps no statistics of its own; the numbers are found at `sda`…`sdd`.
- **Do not boot from `revo0`.** There is no initramfs integration; the
  drive is intended as a data disk.

### When an SSD fails or the card disappears

The driver immediately marks the drive as failed: all further accesses
fail with an error (no hang, no silent continued writing), `/dev/revo0`
disappears, the remaining SSDs are released. There is no degraded mode
and no rebuild.

- Unmount the file system (`sudo umount -l /mnt/revo`, if necessary).
- Look at `revoctl status` and
  `sudo dmesg | grep -iE 'openrevo|mvsas|sd[a-d]'`.
- If it was a temporary problem (contact, cable, reboot) and all four
  SSDs are back: `sudo revoctl scan` – the drive comes back
  write-protected; `fsck` before mounting again.
- If an SSD is really defective, the data of the drive is lost.

(These procedures have been verified in virtual tests, not yet on the
real card.)

## Destroying or recreating the drive

```bash
sudo umount /mnt/revo
sudo revoctl ro revo0
sudo revoctl destroy revo0      # asks for the array UUID as confirmation
```

After that the SSDs are released and empty (the next `revoctl scan` shows
`VALIDATED`), all data of the drive is unreachable. Adjust the autostart
entry (`revoctl autostart … off` beforehand, or the line in
`/etc/openrevo/arrays.conf`) and the fstab line, otherwise the unit
reports a missing array at the next start.

## Command overview

| Command | Effect | writes to the SSDs? |
|---|---|---|
| `revo-inventory [--signatures]` | shows card and members | no |
| `revoctl status` | state of all cards (without root) | no |
| `revoctl scan` | look for cards, claim SSDs | no |
| `revoctl init CARD --backup-dir DIR [--chunk-kib N]` | create the drive | **yes**, metadata |
| `revoctl rw CARD` / `ro CARD` | allow / forbid writing | no |
| `revoctl release CARD` | tear down the drive, release the SSDs | no |
| `revoctl destroy CARD` | erase metadata (destroy the drive) | **yes**, metadata |
| `revoctl autostart CARD rw\|ro\|off` | entry for starting at boot | no |
| `revoctl up` / `down` | what `openrevo.service` calls | no |
| `revo-verify-read CARD` | compares `/dev/revoN` with the SSDs, read-only | no |
| `revo-baseline` | throughput measurement, read-only (module must not be loaded) | no |

## Troubleshooting

| Symptom | Cause and remedy |
|---|---|
| `revoctl: the openrevo module is not loaded` | `sudo modprobe openrevo` (or `systemctl start openrevo.service`) |
| `No cards` after loading | not scanned yet: `sudo revoctl scan`; does `revo-inventory` show four members? |
| State `LOCKED` | Read `reason`. If an SSD is (still) missing: wait a little, `sudo revoctl scan` again. With contradictory metadata do not overwrite anything, clarify the cause first. |
| `init` aborts: "foreign metadata" | old array/file system on the SSDs, see [INSTALL.md](INSTALL.md#before-first-use-what-is-on-the-card) |
| "device is in use" on `ro`, `release`, `destroy` | still mounted or open; `findmnt /mnt/revo`, `sudo lsof /mnt/revo` |
| Writing fails ("Read-only file system"), mounting only possible read-only | drive is `READ_ONLY`: `sudo revoctl rw revo0` |
| After booting `/mnt/revo` is empty | `systemctl status openrevo.service mnt-revo.mount`; does `/dev/disk/by-uuid/<fs-uuid>` exist? If the link is missing, the udev rule is missing → `sudo sh packaging/install.sh` |
| Boot hangs for 90 s | fstab line without matching udev rule or with wrong UUID |
| `umount: target is busy` | a terminal is still in `/mnt/revo` (`cd ~`) |
| Machine freezes after wake-up | Suspend, see [No suspend](#no-suspend) |
| Module does not load after kernel update | `dkms status`; `sudo dkms autoinstall` |

Driver messages: `sudo dmesg | grep openrevo`.

## Reading data without the module

The format is openly documented ([LAYOUT.md](LAYOUT.md)) and corresponds
to `dm-striped` with 1 MiB offset. The data is therefore readable without
OpenRevo as well – for instance from a rescue system. With four members
and 512 KiB chunks (1024 sectors):

```bash
# <length> = size of /dev/revo0 in sectors (revoctl status / array_sectors)
sudo dmsetup create revo-rescue --readonly --table \
  "0 <length> striped 4 1024 /dev/<m0> 2048 /dev/<m1> 2048 /dev/<m2> 2048 /dev/<m3> 2048"
sudo mount -o ro /dev/mapper/revo-rescue /mnt/rescue
```

`<m0>…<m3>` = `member_index` from the metadata; after initialisation this
is the order that `revo-inventory` shows (index 0 to 3, sorted by PHY).
With 128 KiB chunks, `256` takes the place of `1024`. The tests verify
this equivalence byte for byte in both directions.

The backups that `revoctl init` creates (`…-first-MiB.img`) restore the
state **before** initialisation:
`dd if=… of=/dev/<member> bs=1M count=1 conv=fsync` – only with the drive
released and only if that is exactly what you want.

## Removal

```bash
sudo umount /mnt/revo
sudo systemctl disable --now openrevo.service
sudo sed -i '/x-systemd.requires=openrevo.service/d' /etc/fstab
sudo sh packaging/install.sh --uninstall
sudo rmmod openrevo
```

The data on the SSDs and `/etc/openrevo` are preserved. Only lift the
masking of suspend once the card has been removed from the machine.
