# Phase 0 – Inventory and baseline

Test system: Kubuntu 26.04, kernel 7.0.0-44-generic, 2026-11-24.
All commands in this section are read-only. Serial numbers and WWNs are
shown as short hashes (`revo-inventory --redact`); the mapping remains
unambiguous.

## Status

| Part | Status |
|---|---|
| Inventory via sysfs (without root) | done, result below |
| Inventory tool with dynamic PCI mapping | `tools/revo-inventory`, 18 tests |
| Signatures (`wipefs -n`) | done: **md RAID superblock on all four members**, see below |
| Baseline (fio reading, dm-striped read-only) | first run done, result below; cause of the difference open |
| SMART of the members | **open** |
| `perf`/`blktrace` analysis of the bottleneck | **open** |

## Signatures (2026-11-24, `revo-inventory --signatures`)

All four members carry `linux_raid_member` at offset `0x1000`
(md superblock version 1.2), no OpenRevo metadata.

- So there is an **earlier mdadm array** on the card. Whether it still
  contains data that is needed is not known and has to be clarified before
  any write.
- The md 1.2 superblock is located at 4 KiB – **exactly where OpenRevo writes
  its primary superblock.** An initialisation makes the md array impossible
  to assemble. `revoctl init` does back up the first MiB of each member, but
  refuses to work here without `--overwrite-foreign`; the kernel requires
  `confirm=ERASE-FOREIGN-METADATA` instead of `ERASE` for this
  (added after this finding, test `t_foreign_metadata_guard`).

**Addendum 2026-11-25:** The old md array was removed at the owner's request
(`mdadm --zero-superblock` on all four members, after stopping `md0` and
removing the leftover mapping of the baseline run). Check with
`revo-inventory --signatures`: `wipefs: (none)` on all four members.
Backup of the first MiB of each member before erasing: `~/revo-md-backup/`.

## Baseline, first run (2026-11-24, `baseline-20261124-191413/`)

fio reading, `bs=1M`, `iodepth=16`, libaio, O_DIRECT, 30 s.

| Run | Throughput | Note |
|---|---|---|
| four members in parallel (one job each) | 1074 MiB/s total, approx. 268 MiB/s per member | all four at 99.7 % utilisation; mean request size 512 KiB (= `max_sectors_kb`) |
| dm-striped, 128 KiB chunks, one job | 526 MiB/s | latency very uniform (30.3 ms ± 1 ms per 1 MiB request) |

Assessment:

- The upper limit of around 1.07 GiB/s is well below the just under 2 GB/s
  of the PCIe link. The bottleneck is therefore below it, at the SSDs or
  mvsas (a single interrupt for the whole card, `queue_depth` 32 per member).
- Striping halves the throughput in this measurement. However, the two runs
  are not loaded equally: in parallel, 16 MiB are outstanding per member
  (full NCQ depth), across the stripe set 16 MiB in total, i.e. only 4 MiB
  per member. **Assumption, not measured:** the lower effective queue depth
  per member explains the difference, not the striping itself.
  `revo-baseline -m` varies queue depth and request size on both sides for
  this purpose.
- For the goal of "parity with md-raid0", the comparison under equal load is
  what counts. Reference value until further notice: 526 MiB/s at `bs=1M`,
  `iodepth=16`.
- Settings of the members during the run: scheduler `mq-deadline`,
  `nr_requests` 256, `read_ahead_kb` 256, write cache on, no FUA.

### Follow-up measurement 2026-11-25: cause of the difference

The "queue depth" assumption was wrong: `/dev/revo0` also delivers
522 MiB/s with `iodepth=64`. The decisive factor is the request size at the
members:

| four members in parallel | commands/s (card) | Throughput |
|---|---|---|
| `bs=1M` → 512 KiB requests | approx. 2100 | 1074 MiB/s |
| `bs=128k`, `iodepth=32` | 4155 | 519 MiB/s |

The card therefore needs around 0.24 ms per 128 KiB command and 0.48 ms per
512 KiB command (all four members taken together): a high fixed share per
command. A stripe set with 128 KiB chunks breaks large accesses up into
128 KiB commands and therefore ends up at around 520 MiB/s – dm-striped and
OpenRevo alike. **Conclusion: 512 KiB as the chunk size** (=
`max_sectors_kb` of the members) should reach about 1 GiB/s sequentially;
larger chunks yield nothing more.

**Measured on 2026-11-25** after re-initialisation with 512 KiB chunks:
`/dev/revo0` reads **965 MiB/s** with `bs=1M`, `iodepth=16` (previously 526),
which is 90 % of the parallel upper limit of 1074 MiB/s. Comparison with the
members (`revo-verify-read`) identical. Recommendation for this card:
`revoctl init --chunk-kib 512`.

Write test with 512 KiB chunks (fio, crc32c verify, error-free, comparison
with the members identical):

| Run | Write | Read back |
|---|---|---|
| sequential, `bs=1M`, 8 GiB | 414 MiB/s (128 KiB: 403) | 774 MiB/s (128 KiB: 512) |
| random, `bs=4k`, `iodepth=32`, 1 GiB | 99,700 IOPS (into the write cache) | 5526 IOPS |

Sequential writing does not depend on the chunk size. What stands out are
the only around 5500 IOPS for 4 KiB reads: this matches the upper limit of a
few thousand read commands per second that the member measurement already
showed. Cross-check (4 KiB random read, 20 s): directly on the four members
(`iodepth=8` each) 5572 IOPS, via `/dev/revo0` (`iodepth=32`) 5513 IOPS. The
limit is therefore below the driver (card, SSDs or mvsas); the driver costs
around 1 % here. Where the limit comes from has not been investigated
(`perf`, `blktrace` open).

### Baseline with variation (2026-11-25, `baseline-20261125-093802/`)

`revo-baseline -m`, before the module was loaded for the first time,
read-only, 30 s each. Not evaluated until midday on 25 Nov (the output was
in the project folder).

| Run | Throughput |
|---|---|
| members in parallel, `bs=1M`, `iodepth=16` each | 1073 MiB/s |
| members in parallel, `bs=1M`, `iodepth=4` each | 1069 MiB/s |
| members in parallel, `bs=512k`, `iodepth=8` each | 1073 MiB/s |
| members in parallel, `bs=128k`, `iodepth=32` each | 530 MiB/s |
| dm-striped (128 KiB), `bs=1M`, `iodepth=16` | 527 MiB/s |
| dm-striped (128 KiB), `bs=1M`, `iodepth=64` | **935 MiB/s** |
| dm-striped (128 KiB), `bs=4M`, `iodepth=16` | 928 MiB/s |
| dm-striped (128 KiB), `bs=512k`, `iodepth=64` | 739 MiB/s |
| dm-striped (128 KiB), `bs=128k`, `iodepth=64` | 527 MiB/s |

**This corrects an earlier statement.** dm-striped reaches 935 MiB/s with
128 KiB chunks given enough outstanding accesses; OpenRevo only got to
522 MiB/s with 128 KiB chunks and `iodepth=64`. "Parity" therefore only held
at `iodepth=16`. Probable cause (read up in the kernel source, not
measured): with dm-striped, the scheduler of the members merges adjacent
128 KiB pieces back into 512 KiB commands as soon as the queue fills up.
OpenRevo lets the block layer split with `bio_split_to_limits()`; that marks
the pieces with `REQ_NOMERGE`, and the mark is retained when they are passed
on to the member – merging is thereby switched off. md-raid0 splits with
`bio_submit_split_bioset()` without this mark. With 512 KiB chunks this is
irrelevant on this card (one chunk is already a full command).

### Side effect of the first run (fixed in the script)

The mapping started at sector 0 of the members and thus exposed the md
superblock of `sda` at 4 KiB. udev/mdadm thereupon put `md0` (inactive) on
top of the mapping; removing the mapping therefore failed silently. Nothing
was written (mapping read-only, md0 inactive).
Cleanup:

```bash
sudo mdadm --stop /dev/md0
sudo dmsetup remove revo-ref-157742
```

The script now creates the mapping from 1 MiB onwards like OpenRevo (no old
signature visible), reports a failed removal loudly and does not start as
long as an old mapping exists. The figure of 526 MiB/s still comes from the
run starting at sector 0.

## Inventory

```text
Card 0000:06:00.0  [1b85:1041]  OCZ RevoDrive 3 X2 PCIe SSD 240 GB (Marvell SAS Controller) (rev 02)
  subsystem 1b85:1041, revision 0x02, driver mvsas (0.8.16)
  link 5.0 GT/s PCIe x4 (max x8), reset: pm bus, IOMMU group 13
  members: 4 found, 4 expected
    [0] sda  phy 0  6:0:0:0  234441648 sectors (111.8 GiB)  OCZ-REVODRIVE3 X2 fw 2.25  serial …ac7f54ca  512/512
    [1] sdb  phy 1  6:0:1:0  234441648 sectors (111.8 GiB)  OCZ-REVODRIVE3 X2 fw 2.25  serial …2005d431  512/512
    [2] sdc  phy 4  6:0:2:0  234441648 sectors (111.8 GiB)  OCZ-REVODRIVE3 X2 fw 2.25  serial …60cb65ce  512/512
    [3] sdd  phy 5  6:0:3:0  234441648 sectors (111.8 GiB)  OCZ-REVODRIVE3 X2 fw 2.25  serial …89e9e0f5  512/512
  reported capacity: 480136495104 bytes (447.2 GiB)
```

Findings compared with section 2 of the plan:

- **Members identified unambiguously.** Four disks sit under
  `0000:06:00.0/host6/port-6:N/end_device-6:N/…`. Four different serial
  numbers and four different WWNs: the members are presented as independent
  devices.
- **PHY numbers are 0, 1, 4, 5** (not 0–3). The member order during
  initialisation follows the PHY number; on this card that yields the same
  order as the SCSI target IDs.
- **No holders, no partitions, nothing mounted**; `/proc/mdstat` empty.
- **Reset methods:** `pm bus` (no FLR) – this answers the open question from
  the plan. A reset is never triggered by the driver.
- **Capacity contradiction confirmed:** the PCI name says 240 GB, the sum of
  the members is 480.1 GB. The tool reports this as a note and derives the
  capacity exclusively from the members. Whether the reported 4 × 120 GB are
  physically present is still **not verified** (that requires the approved
  write tests from phase 5).
- **DISCARD:** the members report discard support
  (granularity 512 B, max. 2 GiB). The aggregate deliberately does not offer
  it in 1.0.
- Logical/physical block size 512/512.
- System drive `nvme0n1` (Samsung 970 EVO Plus) is attached to
  `0000:09:00.0` and is not touched by any tool of this project.

Expected geometry after an initialisation with 128 KiB chunks (covered by
the layout test `revo_test_capacity_from_members`): 234,439,424 usable
sectors per member, 937,757,696 sectors (447.2 GiB) in total.

## Still to be run (root, read-only)

```bash
# Details of the old md array (level, size, creation date)
for d in sda sdb sdc sdd; do sudo mdadm --examine /dev/$d; done

# SMART per member (ATA passthrough via mvsas may be limited)
for d in sda sdb sdc sdd; do sudo smartctl -x /dev/$d; done   # check names with revo-inventory first

# Baseline with variation of queue depth and request size (approx. 5 minutes)
sudo sh tools/revo-baseline -m -t 30
```

`revo-baseline` takes the members from the inventory (no fixed device
names), refuses to work if there are holders, partitions or an incomplete
topology, and works exclusively with `fio --readonly` and
`dmsetup create --readonly`.

For the bottleneck analysis, accompany the same runs with
`perf record -a -g -- sleep 30` or `blktrace -d /dev/<member> -w 30`.
Expectation according to the plan: PCIe 2.0 x4 limits to just under 2 GB/s;
the probable bottleneck is the interrupt/queue model of mvsas or the
SandForce controller. Only the measurement decides – and sets the acceptance
threshold for phase 5 (parity with md-raid0 "within a few percent").

## Backups before every write test

Before phase 5 (and before `revoctl init` on the real card), images of all
four members onto a separate medium (4 × 112 GiB), e.g.:

```bash
sudo dd if=/dev/<member> of=/backup/revo-<phy>.img bs=4M status=progress conv=fsync
```

Write only after that and only with explicit approval.
