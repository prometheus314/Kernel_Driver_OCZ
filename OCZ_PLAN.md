# OCZ_PLAN.md – OpenRevo

**Status:** development plan, not a finished driver · **As of:** 2026-11-24 · **Revision:** 2  
**Development base:** Linux 7.0, Kubuntu 26.04 / 7.0.0-44-generic  
**Supported kernels:** 6.12 LTS and later; mandatory tests on 6.12, 6.18, 7.0 and the next LTS version (presumably 7.3)  
**Language:** C (kernel C following upstream conventions) · **License:** GPL-2.0

### Changes from revision 1

- No mvsas fork any more. OpenRevo is a standalone module on the block layer; the hardware stays with the unmodified stock mvsas.
- The frontend is bio-based (`submit_bio`), not blk-mq.
- Hot path modelled on `raid0.c`: the block layer splits, the module only rewrites target and sector.
- 1.0 goal: members exclusively claimed, but visible. Hiding them completely is an optional extension after 1.0.
- Kernel window fixed concretely, compat strategy and CI matrix added.
- Baseline measurement as phase 0 before any implementation.
- DISCARD/TRIM removed from 1.0.
- Non-goals, blkid detectability of the metadata and test topology with `scsi_debug` added.

All statements about kernel APIs in this plan are working assumptions and are checked against the sources of the mandatory kernels in the API spike (phase 1/2).

## 1. Mission and target picture

Functionally rebuild the original OCZ RevoDrive driver: exactly one usable logical drive per supported PCIe card (`/dev/revo0`, `/dev/revo1`, …), which distributes the data across the SSD members in the kernel. No permanent userspace I/O service, no VFIO, no proprietary binary modules.

The hardware access is neither reinvented nor forked. The stock driver `mvsas` operates the card unmodified; OpenRevo sits as a standalone module on top of the block devices it provides.

**Added value over md-raid0 plus a udev rule:** automatic assignment of the members via the PCI topology, a fixed device name per card, a race-free exclusive claim of the members and a locked aggregate when the topology is incomplete or ambiguous. A speed advantage over md-raid0 is not the goal and not to be expected; the goal is parity.

**Quality goals:** maximum throughput means adding nothing to the path below the module (no allocation, no lock, no thread of its own in the normal case). Stability means leaving error handling and reset in SCSI EH and libata and keeping as little state of its own as possible.

**Visibility of the members:** In version 1.0 the members remain visible as `sd` devices, but are locked against mounting and foreign exclusive opens by the kernel claim. Hiding them completely is optional (section 3, variant B).

**Non-goals for 1.0:**

- Booting from `/dev/revoN` and initramfs integration.
- DISCARD/TRIM, WRITE ZEROES.
- Redundancy, degraded operation, rebuild.
- Binary compatibility with the original OCZ VCA layout.

**Scope:** A functional rebuild is not the same as a binary-compatible VCA 2.0 rebuild. The original OCZ data layout and proprietary commands are unknown. Without reliable documentation or reference measurements, no claim of original VCA compatibility. Old data must never be interpreted automatically as the new layout.

## 2. Reference hardware and established findings

| Property | Finding |
|---|---|
| PCI ID / subsystem | 1b85:1041 / 1b85:1041 |
| Revision | 02 |
| Controller family | `chip_9485` according to the mvsas PCI table |
| PCI address (test system only) | 0000:06:00.0 |
| PCIe link | 5 GT/s, x4 currently; x8 according to the controller capability |
| BAR0 / BAR2 | 128 KiB / 256 KiB |
| Reset | FLR not supported; alternative methods still open |
| IOMMU group | 13; isolation not checked |
| Driver | mvsas 0.8.16 |
| Detected members | four ATA devices, SCSI 6:0:0:0 to 6:0:3:0 |
| Model / firmware | OCZ-REVODRIVE3 X2 / 2.25 |
| Reported capacity | 111.8 GiB each; total approx. 447.2 GiB |
| System drive | Samsung 970 EVO Plus 1 TB (`nvme0n1`); leave strictly untouched |

**Capacity contradiction:** The PCI name database says 240 GB, the four reported capacities add up to roughly 480 GB. Probable explanation: the PCI ID is shared across several capacity variants and the database name comes from a 240 GB model. This is a conjecture. The real capacity, unique identity and independence of the members must be verified before writing is enabled. Do not derive any capacity from the PCI ID or the model name.

**Performance limit:** PCIe 2.0 x4 delivers at most 2 GB/s per direction before protocol overhead. Further bottlenecks below the module: mvsas (interrupt and queue model), NCQ depth per member, SandForce controller. Where the actual bottleneck lies is clarified by phase 0.

## 3. Architecture decision

```mermaid
flowchart TD
    A[File system / applications] --> B[revo gendisk, bio-based]
    B --> C[Remap: rewrite member and sector]
    C --> D[sd block devices of the members, exclusively claimed]
    D --> E[SCSI / libsas / libata / stock mvsas]
    E --> F[Marvell 9485 / OCZ PCIe card]
    F --> G[SSD members]
```

**Fundamental decisions:**

- **No mvsas fork.** A fork would depend on libsas internals, which change frequently between kernel versions, and would contradict the goal of version portability. OpenRevo uses exported block layer interfaces only.
- **Bio-based frontend.** A stacking driver implements `submit_bio` in the `block_device_operations`, like md and dm. A blk-mq frontend would require request clones and brings no gain here.
- **Error handling stays below.** Timeouts, resets and retries are handled by SCSI EH and libata. OpenRevo passes errors upwards and stops the array.

**Variant A – goal for 1.0:** Standalone module on the existing `sd` block devices. Members are opened exclusively with a holder. They remain visible; root can still read and write them through a non-exclusive open. UDisks/udev rules are UI protection only.

**Variant B – optional extension after 1.0:** Members without public `sd` devices. The candidate is the `no_uld_attach` mechanism on the SCSI device, with which RAID HBAs hide their member disks from `sd`. Costs:

- The hook sits in the host template of mvsas, so a small mvsas patch is needed. This reintroduces the maintenance effort of a fork on a small scale.
- Without `sd`, READ/WRITE, SYNCHRONIZE CACHE and further commands have to be built by the module itself as passthrough requests.
- Stock mvsas and the patched version must not control the same PCI function at the same time.

**Decision gate (early, in phase 1):** A short spike checks whether variant B is feasible with a small, isolated patch. The result is documented; it does not change the 1.0 goal. No direct injection of private SAS tasks bypassing libsas/libata, no hacks on `sd`, no faked SCSI responses.

## 4. Source code base and references

| Source | Use |
|---|---|
| `drivers/md/raid0.c` | Model for remap path, limits, flush handling |
| `drivers/md/dm-stripe.c` | Reference for mapping; comparison implementation in tests |
| `block/`, `include/linux/blkdev.h`, `include/linux/bio.h` | gendisk, queue limits, BIO life cycle |
| `drivers/scsi/mvsas/` | read reference only: PCI ID table, host template, topology |
| `drivers/scsi/libsas/`, `drivers/ata/` | read reference only: transport, discovery, error handling |

Primary sources:
- [RAID0](https://github.com/torvalds/linux/blob/v7.0/drivers/md/raid0.c)
- [Device Mapper Striping](https://github.com/torvalds/linux/blob/v7.0/drivers/md/dm-stripe.c)
- [Striped target documentation](https://docs.kernel.org/admin-guide/device-mapper/striped.html)
- [mvsas (Linux v7.0)](https://github.com/torvalds/linux/tree/v7.0/drivers/scsi/mvsas)
- [Historical OCZ support patch](https://lkml.rescloud.iu.edu/hypermail/linux/kernel/1110.1/00166.html)
- [Commit for PCI ID support](https://git.zx2c4.com/linux-dev/commit/?id=99a700bcc75429ba84a672d04f0b650dcc5b3042)
- [External kernel modules](https://docs.kernel.org/kbuild/modules.html)
- [Kernel licensing rules](https://docs.kernel.org/process/license-rules.html)
- [Kernel releases and LTS lifetimes](https://www.kernel.org/category/releases.html)

Additionally obtain the exact Ubuntu source state for the installed ABI and pin commit/tag, configuration and package version in the repository. `v7.0` is a reference, not automatically identical to Ubuntu 7.0.0-44. If code is taken over from `raid0.c` or `dm-stripe.c`, preserve the copyright and SPDX notices and document changes traceably.

## 5. Repository structure (draft)

```text
openrevo/
  OCZ_PLAN.md
  README.md
  LICENSES/
  driver/
    Kbuild
    Makefile
    revo_core.c             # card object, state machine, percpu_ref
    revo_discovery.c        # topology interface, PCI/member detection
    revo_layout.c           # mapping and metadata validation (KUnit-testable)
    revo_io.c               # submit_bio, remap, flush fan-out
    revo_block.c            # gendisk, queue limits
    revo_recovery.c         # member failure, quiesce, remove
    revo_sysfs.c            # status and diagnostics
    revo.h
    compat/                 # compile probes and wrappers per API break
  tools/                    # inventory, explicit initialisation
  tests/                    # KUnit, null_blk/loop, scsi_debug topology, fio
  ci/                       # kernel matrix, sanitizer configurations
  docs/                     # layout, symbol list, recovery, measurement logs
  packaging/                # DKMS, module signing, udev optional
  patches/                  # only for variant B: mvsas patch, optional
```

File names are a draft, not a statement about functions already implemented.

## 6. Generic detection and life cycle

- Whitelist of confirmed OCZ PCI IDs; initially `1b85:1041` only. Further IDs from mvsas are candidates, not automatically approved models.
- Assign members exclusively via PCI parentage and stable transport topology; no `/dev/sdX`, host number, BAR or capacity constants.
- **Encapsulate discovery behind an interface.** The topology query (which block device belongs to which card, on which port) is a replaceable layer, so that tests can substitute `scsi_debug` hosts or a test implementation for it.
- Record serial number/WWN (if present), port/PHY, sector sizes, capacity and firmware; detect missing or duplicate identities.
- **Member order:** deterministically from the PHY/port number at first initialisation, afterwards exclusively from validated metadata.
- Manage several cards separately. No mixing of members. An incomplete or ambiguous topology leads to a locked aggregate.
- Wait for asynchronous discovery; no fixed sleep as the completion criterion. Test scan, hotplug and remove races.
- States: DISCOVERING → VALIDATED → READ_ONLY → ACTIVE; errors lead to FAILED/QUIESCING → REMOVED. Write mode only after explicit initialisation or a validated layout of its own.
- **Life cycle via `percpu_ref`:** Every I/O holds a reference; quiesce and remove block new I/Os, wait for the last completion and only then release resources. No lock and no shared atomic counter in the I/O path.
- Device name `revoN`, partitions `revoNpM`, dynamically assigned major number.

## 7. Data layout and RAID 0 algorithm

Initially equally sized usable member areas; limit unequal capacities to the smallest member, no RAID zones in version 1. All calculations in 64 bits with overflow and alignment checks. Unit in the mapping function: Linux sectors of 512 bytes; additionally take the physical/logical block size into account.

**Chunk size only as a power of two**, so that the hot path gets by without division. For N members, chunk size C = 2^s sectors, logical sector L:

```text
chunk_index = L >> s
member      = chunk_index % N            # for N = 4: chunk_index & 3
member_lba  = data_offset[member] + ((chunk_index / N) << s) + (L & (C - 1))
usable      = N * round_down(min(member_usable_sectors), C)
```

For N as a power of two, modulo and division are likewise replaced by mask and shift; for other N one 64-bit division per BIO remains. Starting value 128 KiB per member (256 sectors); with four members 512 KiB full stripe. Measure 64/128/256/512 KiB against each other. Tests for first/last sectors, transitions, large values, unequal capacities and offsets.

**Own layout `OpenRevo v1`:** versioned metadata with magic, card/array UUID, member ID and index, count, chunk size, data offset, usable size, generation and checksum. Specify reserved aligned areas and redundant copies before the format is fixed. Align the data offset to 1 MiB.

**Detectability for other tools:** Magic at a fixed, documented offset, so that `blkid`/`wipefs` can recognise the members as in use. Without that, installers and partitioners offer the members as empty disks. A libblkid patch is planned for the time after the format has been fixed; until then document it as a known limitation.

No overwriting of historical metadata. Activation only with a complete, consistent set. Do not perform layout changes implicitly. No redundancy: failure of one member endangers the entire array.

## 8. I/O, consistency and error handling

**Hot path (READ/WRITE):**

- Set `chunk_sectors` in the queue limits to the chunk size. The block layer then splits at chunk boundaries; every incoming BIO hits exactly one member.
- Remap in place: rewrite target device and sector in the BIO and pass it on. No clone, no parent tracking, no completion of its own, no allocation.
- No workqueue, no thread of its own; the completion runs in the context of the lower device.
- Pass `REQ_NOWAIT` through, provided all members support it.
- A defensive split path for BIOs that cross a chunk boundary despite the limits is kept as a fallback with its own `bio_set` and is tested.

**Queue limits:** derive them from the members via the kernel's stacking helpers, not by hand. `io_min` = chunk size, `io_opt` = stripe width. Set read-ahead on the aggregate only.

**FLUSH/PREFLUSH/FUA:**

- Empty flush BIO: distribute to all members (one clone per member from a `bio_set`, chained), completion only after all responses. This is the only regular path with allocation.
- Write BIO with PREFLUSH: first flush all members, then the data without PREFLUSH to the target member.
- FUA: pass through with the data BIO to the target member; offer FUA on the aggregate only if the lower device provides it for real or through correct emulation.
- No successful completion before the required persistence.

**DISCARD/TRIM and WRITE ZEROES:** not in 1.0. The aggregate reports no discard support. Rationale: discard across stripe boundaries requires a separate range calculation per member, and TRIM on SandForce behind libsas/SAT is unverified. Later inclusion only with proven support by all members.

**Errors:**

- No retries of its own. Report errors of a member to the block layer.
- On member failure or removal, mark the aggregate as dead (`blk_mark_disk_dead()` or the equivalent of the respective kernel version), reject new I/Os, state FAILED. No degraded RAID0, no automatic rebuild.
- Enable suspend/resume, shutdown, module remove and controller reset only after passed tests. No blind bus reset.

**Tuning of the members (userspace, documented, not enforced in the module):** I/O scheduler `none`, `nr_requests`, IRQ affinity of mvsas. Adopt each setting only with a measurement from phase 0/5.

**SMART/health:** per member via the existing devices; the array status must not mask member errors. No invented aggregated SMART values.

## 9. Safety rules for all implementation steps

- Default mode: diagnostics only, no changes to storage media. The read-only prototype must reject write and other mutating requests.
- No automatic `wipefs`, `mkfs`, RAID create, firmware update, secure erase or PCI unbind.
- Before hardware tests, create backups/images of all members on a separate medium; log existing signatures. Read images only once the assignment has been verified. Do not import old VCA data without a confirmed layout.
- Write tests initially on virtual test disks only. On the real card only after explicit approval and confirmed device identity; no tests on the NVMe system drive.
- Check exclusivity of the lower devices and the absence of mounts, swap, holders and existing RAID/LVM use before activation. Race-free claims in the kernel instead of a mere preliminary check.
- Baseline measurements on the card only via mappings created read-only (section 13); no `mdadm --create` on the real members.
- Never blacklist mvsas globally. For variant B only, the following applies in addition: stock mvsas and the patched version not on the same PCI function at the same time.

## 10. Phases and acceptance criteria

| Phase | Version | Work package | Acceptance |
|---|---|---|---|
| 0 | – | Inventory; read-only baseline on the card (individual members in parallel, dm-striped read-only); `perf`, `blktrace` | Members uniquely identified; numbers and bottleneck documented; no write accesses |
| 1 | 0.1 | Skeleton on `null_blk`/loop: bio-based gendisk, remap path, read-only; layout library with KUnit; spike on variant B | byte-exact against dm-striped; writes rejected; spike result documented |
| 2 | 0.2 | Compat layer, symbol list, CI matrix (6.12, 6.18, 7.0, mainline rc) with sanitizers | builds and passes tests on all mandatory kernels |
| 3 | 0.3 | Discovery via PCI topology, exclusive claim, metadata v1, state machine | two simulated cards kept separate; missing/duplicate members detected; locked aggregate on ambiguity |
| 4 | 0.5 | Explicit initialisation, write path, flush/FUA, remove and error paths | fio verify and persistence tests passed virtually; fault injection without UAF/hangs; no silent errors |
| 5 | 0.7 | Hardware: first read-only, then approved write tests; measure chunk sizes and tuning | verified capacity; fio verify error-free; throughput within a few percent of md-raid0 |
| 6 | 0.9 | DKMS, signing, documentation; next LTS version into the mandatory matrix | install/upgrade/uninstall and recovery reproducible |
| 7 | 1.0 | Release for confirmed models | all mandatory checks passed; known limitations documented |

Optional work packages after 1.0, each standalone:

- **Variant B:** Members without public `sd` devices, provided the spike from phase 1 has shown a viable path.
- **DISCARD/TRIM.**
- **VCA compatibility (research):** obtain the original driver legally, document version/license/hash, examine the historical layout on the basis of images, validate read-only import separately. No dependency on proprietary code in the standard driver.

## 11. Build and kernel compatibility

Kernel modules have no stable internal ABI. "For all newer kernels" here means: source-portable within a defined window and tested on every mandatory version, not a single `.ko` for all.

**Kernel window:**

| Role | Kernel | Rationale |
|---|---|---|
| Development base | 7.0 (Ubuntu 7.0.0-44) | target system |
| Lower bound | 6.12 LTS | oldest LTS version with the current block API (assumption, check in the spike); maintained until December 2028 according to kernel.org |
| Mandatory test | 6.18 LTS | most recent LTS version; maintained until December 2028 |
| Mandatory test once released | next LTS version | presumably 7.3; not yet officially named |
| Early warning | mainline rc | may fail; shows API breaks before the release |

Kernels below 6.12 are not supported. The lower bound is raised when an LTS version reaches its end of maintenance.

**Compat strategy:**

- List of all kernel symbols used in `docs/`; exported symbols only, as few as possible. No private symbol hacks; if a symbol is missing, the design is changed.
- Compile probes per API break instead of `LINUX_VERSION_CODE` comparisons, because distribution kernels contain backports. Wrappers live in `compat/`, the rest of the code stays free of version branches.
- Known breaking points to be checked in the spike: opening and claiming block devices, `queue_limits` API and limit stacking, creating the gendisk, split helpers for BIOs.

**CI:** every commit builds against all mandatory kernels with GCC and Clang, `W=1`, sparse; tests run with KUnit as well as KASAN, lockdep and KCSAN.

Preparatory commands (install development tools only, no SSD change):

```bash
sudo apt install build-essential git linux-headers-$(uname -r) dkms sparse
apt-cache show linux-modules-$(uname -r) | grep -E '^(Source|Version):'
modinfo mvsas
```

Planned build after Kbuild has been created:

```bash
make -C /lib/modules/$(uname -r)/build M="$PWD/driver" modules
```

DKMS only after successful basic validation; with Secure Boot, sign the module correctly, do not switch off Secure Boot wholesale. No automatic activation of an aggregate by the installation.

## 12. Test and benchmark plan

1. **Unit tests** for mapping, metadata, overflows and state transitions (KUnit).
2. **Virtual block devices** (`null_blk`, loop images) for sizes, chunk boundaries, split fallback path, faulty and missing members; `dm-flakey`/fault injection for partial failures.
3. **Topology:** several `scsi_debug` hosts simulate two cards, missing and duplicate members. QEMU does not emulate the Marvell 9485; virtual tests check the aggregation and discovery logic, not the hardware.
4. **Reference comparison** with dm-striped and md-raid0 at the same chunk and the same data offsets: byte-exact match on test images, throughput comparison on the hardware.
5. **Hardware:** first read-only, then approved write tests with `fio` and data verification. Log queue depths, block size, CPU load, p50/p99 latency, errors and temperature. Measure compressible and poorly compressible data separately (SandForce).
6. **Persistence** after a controlled restart, flush/FUA, error and restart behaviour. Power-loss tests only on expendable hardware.

Example of a purely read-only benchmark on a validated aggregate that exists later:

```bash
sudo fio --name=revo-read --filename=/dev/revo0 --readonly \
  --rw=read --direct=1 --ioengine=libaio --bs=1M --iodepth=16 \
  --time_based=1 --runtime=30 --group_reporting
```

**Acceptance:** zero data integrity errors in the entire mandatory test set, no new kernel warnings or hangs, no unexpected write accesses. The performance goal is parity with md-raid0 within a few percent; the concrete threshold is set on the basis of the baseline from phase 0. No promised advantage over NVMe or standard RAID.

## 13. Next concrete work step – phase 0, read-only

**Inventory** on the existing Kubuntu system:

```bash
uname -r
lspci -nnk -d 1b85:
lsblk -d -b -o NAME,SIZE,MODEL,SERIAL,WWN,REV,HCTL,LOG-SEC,PHY-SEC
lsblk -o NAME,TYPE,SIZE,MOUNTPOINTS
lsblk -D
for p in /sys/class/block/sd*; do
    [ -e "$p/device" ] || continue
    printf '%s %s\n' "${p##*/}" "$(readlink -f "$p/device")"
done
ls -l /dev/disk/by-path/ | grep '06:00.0'
cat /sys/bus/pci/devices/0000:06:00.0/reset_method 2>/dev/null || true
```

For every device uniquely identified as a Revo member via the PCI parentage, additionally run `sudo wipefs -n /dev/<member>` and `sudo smartctl -x /dev/<member>` (install smartmontools if necessary; ATA passthrough may be restricted). No blanket loop over all hard disks. Redact serial numbers when passing them on publicly, while preserving the unique assignment.

**Baseline**, only after the four members have been uniquely assigned (here `<m0>` to `<m3>`):

1. Upper bound without aggregation: read all four members simultaneously.

```bash
sudo fio --readonly --rw=read --direct=1 --ioengine=libaio --bs=1M \
  --iodepth=16 --time_based=1 --runtime=30 --group_reporting \
  --name=m0 --filename=/dev/<m0> --name=m1 --filename=/dev/<m1> \
  --name=m2 --filename=/dev/<m2> --name=m3 --filename=/dev/<m3>
```

2. Reference with striping: dm-striped as a read-only mapping. `<length>` = 4 × (member sectors rounded down to a multiple of 256).

```bash
sudo dmsetup create revo-ref --readonly --table \
  "0 <length> striped 4 256 /dev/<m0> 0 /dev/<m1> 0 /dev/<m2> 0 /dev/<m3> 0"
sudo fio --name=ref-read --filename=/dev/mapper/revo-ref --readonly \
  --rw=read --direct=1 --ioengine=libaio --bs=1M --iodepth=16 \
  --time_based=1 --runtime=30 --group_reporting
sudo dmsetup remove revo-ref
```

The mapping writes nothing to the members. The data read is meaningless in content, because the old layout is unknown; only the throughput is measured. Check the command against the device assignment before running it.

3. Accompany both runs with `perf` and `blktrace` to locate the bottleneck (link, mvsas, NCQ, SSD).

**Definition of Done for phase 0 and the first coding step:** inventory and baseline documented; reproducible source checkout of the mandatory kernels; non-destructive inventory tool with dynamic PCI assignment; tests for two cards, missing members and the capacity contradiction. Only then begin the skeleton from phase 1.

## 14. Open risks and assumptions made

- All statements about concrete kernel APIs and the versions that introduced them are unverified working assumptions until the spike; this also applies to the lower bound 6.12.
- The next LTS version has not yet been officially named; 7.3 is an expectation.
- In variant A the members remain reachable for root; the claim does not protect against non-exclusive write accesses.
- Variant B is unverified and presumably requires an mvsas patch.
- The bottleneck presumably lies below the module; real performance, IRQ behaviour of mvsas and NCQ depth have not been measured.
- Reported capacity ≠ established physical capacity; serial numbers, port identity and metadata not yet checked. The explanation of the capacity contradiction is a conjecture.
- Without libblkid support, foreign tools do not recognise the members as in use.
- Original VCA specification and source code not available or not proven.
- External module build, Secure Boot, reset behaviour and suspend/resume are unverified.
- Architecture, the own metadata standard and the 128 KiB starting value are planning decisions, not properties of the original software.
- This plan contains no finished driver implementation and has not been run on the target hardware.
