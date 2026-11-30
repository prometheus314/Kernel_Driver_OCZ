# Test report

As of 2026-11-27, version 0.6.0 (hardware tests of 2026-11-25).

## Which tests run when

| Invocation | What runs |
|---|---|
| `make` (top level) | layout tests in userspace (ASan/UBSan) and tool tests, then the module build if there is a kernel build tree under `KDIR` |
| `make check` | only the two userspace test suites; needs no kernel headers |
| `sh ci/matrix.sh [version …]` | first `make check`, then per kernel: fetch the sources, build the UML kernel and the module (`W=1`, warnings are errors), 21 module tests in UML |
| GitHub workflow `.github/workflows/ci.yml` | on push and pull request: userspace tests and matrix with GCC and Clang; not yet run on GitHub |
| DKMS / `packaging/install.sh` | only the module build, no tests |

## Run of 2026-11-27 (development VM without kernel headers, without root)

| Part | Command | Result |
|---|---|---|
| Layout tests, userspace | `make -C tests/unit check` | 13 of 13 passed |
| Tool tests | `python3 -m unittest discover -s tests/tools` | 28 of 28 passed |
| Top-level `make` | `make` | tests passed; module skipped (no headers under `/lib/modules/…/build`) |
| UML kernel 6.12.119 and module | `sh ci/uml.sh <sources> build` | built, module without warnings (`W=1`); compat switches both not set |
| Module tests in UML 6.12.119 | `sh ci/uml.sh <sources> test` | 21 of 21 passed, including 13 KUnit cases |
| Matrix with userspace step | `sh ci/matrix.sh 6.12.119` | `userspace tests: PASS`, `linux-6.12.119: PASS` (module rebuilt, 21 of 21) |

Not run: the remaining kernels of the matrix (6.18, 7.0, 7.3, mainline;
space and time on the VM), Clang, sparse, the GitHub workflow.
`flex`, `bison` and `m4` were missing on the VM and were unpacked with
`apt-get download` and `dpkg -x` into a directory under `~/.cache`
(see [Reproducing](#reproducing)).

## Measurements on the card

Measured on the RevoDrive 3 X2 with 512 KiB chunks (details:
[PHASE0.md](PHASE0.md)):

| | OpenRevo | for comparison |
|---|---|---|
| sequential read (`bs=1M`) | 965 MiB/s | four SSDs in parallel: 1074 MiB/s |
| sequential write (`bs=1M`) | 414 MiB/s | – |
| 4 KiB random read | 5513 IOPS | four SSDs directly: 5572 IOPS |

The low rate for random reads is a limit of the card, not of the
driver.

## What had been run up to 2026-11-25

| Level | Scope | Result |
|---|---|---|
| Layout library, userspace with ASan/UBSan (`make -C tests/unit check`) | 13 cases | passed |
| Layout library, KUnit in the kernel (the same file) | 13 cases, on every matrix kernel | passed |
| Inventory tool against simulated sysfs trees | 18 cases | passed |
| `revoctl autostart/up/down` against simulated sysfs | 10 cases | passed |
| DKMS build (`dkms build`, without root, separate tree) against Ubuntu 7.0.0-44 | – | module built |
| Module tests in User Mode Linux with KASAN, lockdep, DEBUG_OBJECTS, DEBUG_ATOMIC_SLEEP | 21 tests per kernel | passed on all five kernels |
| Module build against Ubuntu 7.0.0-44-generic, GCC 15.2, `W=1` | – | without warnings |
| `checkpatch.pl --strict` | driver sources | no errors except two false alarms about the `__has_include` line in `compat/revo_crc32c.h`; the `kmalloc_obj` hints are deliberately not implemented (does not exist in every 6.12) |

### Kernel matrix

| Kernel | Role | Build (`W=1`) | 21 module tests | Compat switches |
|---|---|---|---|---|
| 6.12.119 | lower bound, LTS | ok | passed | none set (old API paths) |
| 6.18.65 | LTS | ok | passed | both set |
| 7.0.14 | development base | ok | passed | both set |
| 7.3.6 | next series | ok | passed | both set |
| 7.4-rc4 | mainline, early warning | ok | passed | both set |

According to kernel.org (2026-11-24), 7.3 is listed as "stable", not yet as
"longterm"; the plan's assumption that 7.3 will become the next LTS version
remains unconfirmed.

### The 21 module tests (`tests/virtual/run.py`)

After each test the kernel log is checked for KASAN, lockdep, WARN and
BUG messages; the module is loaded and unloaded anew in every test.

| Test | checks |
|---|---|
| `t_kunit_layout` | layout tests in the kernel |
| `t_load_is_inert` | loading and scanning claim nothing |
| `t_test_mode_gate` | test provider locked without `test_mode=1` |
| `t_blank_set_claimed_no_disk` | blank set: `VALIDATED`, claimed exclusively (also against dm), no disk, not a byte changed; wrong confirmation rejected |
| `t_foreign_metadata_guard` | foreign data at the metadata location (e.g. md superblock): simple confirmation rejected, nothing written |
| `t_destroy_and_reinit` | destroying only when write-protected, not opened and with the UUID; afterwards members blank, re-initialisation with a different chunk size |
| `t_read_only_rejects_writes` | `READ_ONLY`: write accesses fail, members unchanged, no discard/write zeroes |
| `t_stripe_vs_dm_reference` | 4 members, 128 KiB: byte for byte against dm-striped, in both directions |
| `t_stripe_vs_dm_matrix` | 2/3/4/5/8 members, 4 KiB … 512 KiB chunks, byte for byte against dm-striped |
| `t_unequal_members` | unequal capacities: limited to the smallest member |
| `t_split_fallback` | defensive split path without chunk limit: data correct, path was used |
| `t_no_fallback_with_limits` | with limits the block layer splits, fallback remains unused; flush arrives |
| `t_filesystem_persistence` | ext4: journal commits (PREFLUSH+data), release refused while in use, data intact after module reload, read-only again afterwards |
| `t_metadata_damage` | one copy defective (ok), both defective, erased member, foreign array, cloned member, 3 of 4, swapped order, single device |
| `t_member_write_errors` | write errors of a member (dm-flakey) reach the caller as EIO, no silent success |
| `t_two_cards_scsi_topology` | two simulated cards (SCSI hosts) kept separate, port order; duplicate members detected and locked |
| `t_two_cards_data_isolation` | two active arrays without mixing |
| `t_nowait_and_reads` | NOWAIT I/O: correct or EAGAIN |
| `t_missing_member` | missing member: `LOCKED`, cannot be initialised; complete after rescan |
| `t_member_removal_under_io` | member disappears under write load: errors, no hang, array removed, remaining members free |
| `t_member_removal_mounted` | the same under a mounted ext4; module can be unloaded cleanly afterwards |

During development the tests uncovered two real peculiarities that are now
checked specifically: shared storage of scsi_debug targets
(= cloned disks) and the workqueue warning of newer kernels.

## What has not been run

- **On the real card, read only:** sysfs inventory, signatures and one
  baseline run (see [PHASE0.md](PHASE0.md)). The module was loaded on the
  target system (Ubuntu 7.0.0-44) for the first time on 2026-11-25 and
  scanned: PCI discovery finds the card `0000:06:00.0`, four members in
  the order PHY 0/1/4/5, state `VALIDATED`, no disk, no
  kernel warning. Initialised on the same day (128 KiB chunks,
  447.2 GiB, metadata on all members `ok/ok`) and checked by reading:
  `tools/revo-verify-read` compares 2000 random ranges (1.4 GiB) via
  `/dev/revo0` with the members – identical. Read throughput 526 MiB/s
  (`bs=1M`, `iodepth=16`), equal to the dm-striped reference run (526 MiB/s);
  `split_fallback` remained 0. Write test with fio verify (crc32c): 8 GiB
  sequential (403 MiB/s) and 2 GiB random in 256 KiB blocks, no errors;
  subsequent comparison with the members identical. Recognition
  after module reload, `revoctl destroy` and re-initialisation with
  512 KiB chunks: in order, read throughput afterwards 965 MiB/s. ext4 on
  `/dev/revo0`: 4 GiB of random data and around 29,000 files written,
  module unloaded and reloaded, `fsck -fn` clean, all SHA-256 sums
  match, PREFLUSH+data path used. Two real reboots with the
  DKMS module and `openrevo.service`: array comes up by itself; the
  automatic mounting only worked with the udev rule
  `60-openrevo-storage.rules` (see packaging/README.md). Still open on
  the card: error and removal paths, sustained load, kernel update.
- **Suspend/resume: failed, cause below OpenRevo.** With the array
  released, 30 s of suspend-to-RAM; afterwards the first read access to
  a member freezes the machine (hard reboot required, no
  kernel log). `mvsas` has no resume routine. The file system had been
  unmounted beforehand and came back cleanly after the reboot. Conclusion in
  [OPERATION.md](OPERATION.md): disable suspend/hibernate.
- SMART and the bottleneck analysis (`perf`, `blktrace`): open.
- **Throughput comparison read-only and only against dm-striped.** On a par
  with 128 KiB chunks at `iodepth=16`; at `iodepth=64` dm-striped was
  considerably faster (935 versus 522 MiB/s, see [PHASE0.md](PHASE0.md)).
  Not compared against dm-striped with 512 KiB chunks. Unmeasured against
  md-raid0 and for writing.
- **fio verify in the virtual tests:** there is no `fio` in the UML guest;
  data verification is done there by a dedicated verifier (random extents, O_DIRECT and buffered, comparison of the
  entire device with a reference image and with dm-striped).
- **Clang, sparse, KCSAN:** not run (Clang and sparse not
  installed; KCSAN does not exist for UML). The GitHub workflow in
  `.github/workflows/ci.yml` is untested.
- **`bdev_allow_write_mounted=0`**, controller reset,
  power failure, Secure Boot signing: untested.
- **SMP concurrency:** UML runs with one CPU; lockdep checks the
  lock order, real parallelism on multiple cores is unchecked.
- md-raid0 as a second reference (only dm-striped compared).

## Reproducing

```bash
make check
sh ci/matrix.sh 6.12.119 6.18.65 7.0.14 7.3.6 7.4-rc4
```

`ci/matrix.sh` fetches the kernel sources to `~/.cache/openrevo` (other
location: `OPENREVO_CACHE=…`; approx. 8 GB for five kernels plus builds,
around 3 GB for one) and needs `flex`, `bison`, `bc`, `dmsetup`,
`e2fsprogs`. Without root privileges, `flex`, `bison` and `m4` can be
unpacked locally:

```bash
mkdir -p ~/.cache/openrevo/hosttools && cd ~/.cache/openrevo/hosttools
apt-get download flex bison m4 && for f in *.deb; do dpkg -x "$f" root; done
export PATH=$PWD/root/usr/bin:$PATH BISON_PKGDATADIR=$PWD/root/usr/share/bison M4=$PWD/root/usr/bin/m4
```

Permanently: `sudo apt install flex bison`. If the source tree is on a
share without execute permissions, invoke the scripts with `sh` or `bash`;
building takes place outside the source tree anyway.

The tests can also be run directly as root
(`python3 tests/virtual/run.py --module driver/openrevo.ko`); they only use
loop, device-mapper and scsi_debug devices. On the machine with the real
card, UML is nevertheless the better choice.
