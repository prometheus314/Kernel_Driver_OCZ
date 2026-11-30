# Work log

Chronological record of the work on OpenRevo: what was built, measured and
changed on the machine. The individual code changes are shown by the Git
history, summarised in [CHANGELOG.md](../CHANGELOG.md).

Test system: Ubuntu with kernel 7.0.0-44-generic, GCC 15.2, Secure Boot off.
Card: OCZ RevoDrive 3 X2 (PCI 1b85:1041, `0000:06:00.0`), four SSDs behind
the stock driver mvsas, 234,441,648 sectors each, on PHY 0/1/4/5.

## About the Git history

The repository was only created on 2026-11-25, after the hardware tests.
The commits were **reconstructed afterwards**, from two sources:

- **Backup copies of the session.** For 14 files (driver sources,
  `tools/revoctl`, `tools/revo-inventory`, `tests/virtual/run.py`,
  `README.md`, `docs/TESTS.md`) timestamped copies were available, each
  showing the state at the beginning of a work step. These states are
  contained in the history byte for byte.
- **Back-calculated changes.** The remaining code states were calculated
  back from the final state by applying the changes recorded in the session
  log in reverse. For the 14 files above the result matches the backup
  copies at every point in time.

What the history shows and what it does not:

- The commits carry the time of the original work (UTC), accurate to the
  work step, not to the minute. The first implementation of 24 Nov
  (15:19 to 19:12) is only known as the final state of 19:12; its seven
  commits are organised by component, not by the order in which they were
  written.
- `README.md` and `docs/TESTS.md` are contained in all intermediate states.
- No intermediate states of `docs/OPERATION.md`, `docs/PHASE0.md`,
  `docs/LAYOUT.md`, `docs/API-SPIKE.md`, `packaging/README.md`,
  `CHANGELOG.md` and this work log have been preserved; they are in the
  history as of 25 Nov.
- `revo-verify-read` is only contained in the corrected version.
- Changes to the machine itself (fstab, udev, systemd, the SSDs) are not
  in Git, but in the table at the end of this work log.

## 2026-11-24 – Implementation of the plan (version 0.5.0)

Without root privileges, project folder on a CIFS share.

- Phase 0: inventory of the card via sysfs (read-only).
- Phases 1–4: driver, compat layer, tools and tests written.
- Tests without root in User Mode Linux with KASAN and lockdep; kernel
  sources and test kernels under `~/.cache/openrevo` (approx. 14 GB).
- Result: 19 module tests passed on 6.12.119, 6.18.65, 7.0.14, 7.3.6,
  7.4-rc4; module build against the host kernel without warnings.
- Not run: everything on the real card except the inventory; Clang,
  sparse, fio.

Changed on the machine: nothing outside the project folder and
`~/.cache/openrevo`.

## 2026-11-24, evening – first commands as root (run by the owner)

From here on the owner ran all root commands himself in the terminal; the
output was evaluated.

| Time | Step | Result |
|---|---|---|
| | `apt install fio blktrace flex bison` | installed |
| 19:14 | `revo-baseline -t 30` | members in parallel 1074 MiB/s, dm-striped (128 KiB) 526 MiB/s |
| | `revo-inventory --signatures` | **md RAID superblock on all four members** |

Side effect: the reference mapping of the script remained in place because
mdadm had put an inactive `md0` on top of it. Nothing was written. Script
corrected; protection of foreign metadata added to the driver (20 tests, all
five kernels).

## 2026-11-25 – Hardware tests

### Preparation

| Time | Step | Result |
|---|---|---|
| | `mdadm --stop /dev/md0`, `dmsetup remove revo-ref-157742` | leftovers removed |
| | first MiB of each SSD backed up to `~/revo-md-backup` | four files |
| | **`mdadm --zero-superblock` on sda–sdd** (at the owner's request) | old md array removed, `wipefs: (none)` |
| 09:38 | `revo-baseline -m` | see PHASE0.md (only evaluated at midday) |

### First load on the card (module 0.5.0 from `/tmp/openrevo-build`)

| Time | Step | Result |
|---|---|---|
| 10:44 | `insmod`, `revoctl scan` | PCI discovery finds the card, four members in PHY order, `VALIDATED`, nothing written |
| | `revoctl init` (128 KiB), backup to `~/revo-backup` | `/dev/revo0`, 447.2 GiB, `READ_ONLY` |
| 10:51 | `revo-verify-read`, fio reading | data identical; 526 MiB/s |
| 10:55 | `revoctl rw`, fio verify 8 GiB sequential and 2 GiB random | no errors; writing 403 MiB/s |
| | `revo-verify-read` | **false alarm** (buffered comparison); identical after the correction |
| | fio reading, `iodepth=64` | 522 MiB/s – the "queue depth" assumption refuted |
| | fio on the members, `bs=128k` | 519 MiB/s at 4155 commands/s – the request size is what matters |

### Switch to 512 KiB chunks

| Time | Step | Result |
|---|---|---|
| | module rebuilt (with `destroy`), reloaded | array is recognised again as `READ_ONLY` |
| | `revoctl destroy`, `revoctl init --chunk-kib 512`, backup to `~/revo-backup-2` | new array, UUID `59fbfd9e-…` |
| | fio reading | **965 MiB/s** |
| 11:14 | fio verify 8 GiB sequential, 1 GiB random (4 KiB) | no errors; 414 MiB/s writing, 774 MiB/s reading back; 99,700 / 5526 IOPS |
| | 4 KiB random read: members directly versus array | 5572 versus 5513 IOPS – the limit lies below the driver |

### File system

| Time | Step | Result |
|---|---|---|
| | `mkfs.ext4 -L revo /dev/revo0`, mount at `/mnt/revo` | UUID `a9a84f37-…` |
| | 4 GiB of random data, `/usr/share/doc` twice, SHA-256 list in `/root/revo-sums.txt` | 28,979 files |
| | unmount, unload and reload the module, `fsck -fn`, check the sums | clean, all sums match |

### Permanent installation (version 0.6.0)

| Time | Step | Result |
|---|---|---|
| 11:37 | `packaging/install.sh` | DKMS builds and signs, module 0.6.0 installed |
| | `revoctl autostart revo0 rw`, `systemctl enable --now openrevo.service` | array `ACTIVE` |
| | fstab line for `/mnt/revo` added, mounted | sums match |
| 11:41 | **1st reboot** | array comes up; **mounting fails** after 90 s (no `by-uuid` link for `revo*`) |
| 11:46 | udev rule added, `install.sh` again | links present |
| 11:52 | **2nd reboot** | unit finished after 2.3 s, `fsck` and mounting automatic |

### Suspend test

| Time | Step | Result |
|---|---|---|
| | `/mnt/revo` unmounted, `openrevo.service` stopped (array released) | |
| 11:59 | `rtcwake -m mem -s 30` | machine wakes up, members look normal, no kernel message |
| | `dd … iflag=direct` on the members | "Invalid input", without a trace in the kernel log (not clarified) |
| 12:01 | fio reading on `/dev/sda` | **machine freezes completely**, hard reboot required, no kernel log |
| 12:03 | reboot | array and file system come back by themselves |

Assessment: mvsas has no suspend/resume routine; OpenRevo was not holding
the members at that time. Consequence: suspend/hibernate disabled. The
further stages of the test were dropped.

### Conclusion

- Sleep targets masked, `/mnt/revo` handed over to the user, write test
  as the user in order.
- Git repository created.

## What was changed on the machine

| Location | Change | Undo |
|---|---|---|
| SSDs of the card | md superblocks erased; OpenRevo metadata at 4 KiB and 512 KiB; ext4 on the array | backups of the first MiB in `~/revo-md-backup`, `~/revo-backup`, `~/revo-backup-2`; `revoctl destroy` |
| Packages | `fio`, `blktrace`, `flex`, `bison` | `apt remove` |
| `/usr/src/openrevo-0.6.0`, `/var/lib/dkms/openrevo`, `/lib/modules/…/updates/dkms/openrevo.ko.zst` | DKMS module | `packaging/install.sh --uninstall` |
| `/usr/local/sbin/` | `revoctl`, `revo-inventory`, `revo-verify-read` | as above |
| `/etc/systemd/system/openrevo.service` | unit, enabled | as above |
| `/etc/udev/rules.d/60-openrevo-storage.rules` | udev rule | as above |
| `/etc/openrevo/arrays.conf` | array UUID with `rw` | delete the file or `revoctl autostart revo0 off` |
| `/etc/fstab` | one line for `/mnt/revo` | delete the line |
| `/mnt/revo` | mount point, owned by the user | |
| systemd | `sleep`, `suspend`, `hibernate`, `hybrid-sleep`, `suspend-then-hibernate` masked | `systemctl unmask …` |
| `/root/revo-sums.txt` | checksums of the test data | delete |
| `~/.cache/openrevo` | kernel sources and test kernels, approx. 14 GB | delete |

Not touched: the system drive `nvme0n1`; mvsas (unchanged, not
blacklisted); firmware of the card.

## Open

- Kernel update: does DKMS rebuild the module by itself? (Check at the next
  system update: `dkms status`, after the reboot `revoctl status` and
  `findmnt /mnt/revo`.)
- Failure of a member and sustained load on the real card.
- `REQ_NOMERGE` after the split (see PHASE0.md): correction and measurement.
- Cause of the low read limit of the card; SMART; comparison with md-raid0;
  Clang and sparse build; Secure Boot.
