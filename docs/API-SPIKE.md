# API spike: kernel interfaces, compat, variant B

Checked against the sources of 6.12.119, 6.18.65, 7.0.14, 7.3.6 and 7.4-rc4
as well as against the headers and `Module.symvers` of Ubuntu
7.0.0-44-generic. Results of the builds and tests: [TESTS.md](TESTS.md).

## Working assumptions from the plan

| Assumption | Result |
|---|---|
| Bio-based frontend via `submit_bio` in `block_device_operations` | confirmed, unchanged across the whole window |
| "The block layer splits" via `chunk_sectors` | confirmed, but: a bio-based driver has to call `bio_split_to_limits()` itself (like md and dm) |
| Limits via stacking helpers | `blk_set_stacking_limits()` + `queue_limits_stack_bdev()`; `blk_alloc_disk(&lim, node)` validates them |
| Exclusive claim with holder | `bdev_file_open_by_dev(devt, mode, holder, &holder_ops)` |
| `blk_mark_disk_dead()` | present, `EXPORT_SYMBOL_GPL` |
| Lower bound 6.12 | confirmed: builds and passes all tests |
| Remap without clone and without completion | possible (model: raid0 before the introduction of md I/O statistics). Consequence: no I/O statistics on `revoN`, see below |

## Deviations and findings

1. **`block_class` and `disk_type` are not exported.** Discovery therefore
   identifies disks by the names of the class (`block`) and device type
   (`disk`) instead of by pointer comparisons. No private symbols.
2. **Holder callbacks have to release `bd_holder_lock` themselves.**
   `bdev_mark_dead()` calls `->mark_dead()` with the lock held. The callback
   does only the bare minimum (block I/O, schedule work); the teardown runs
   in a workqueue context.
3. **`->free_disk()` is only called for disks that have reached
   `GD_ADDED`.** The error path of `device_add_disk()` therefore releases the
   card reference itself.
4. **`percpu_ref` and "no completion of its own" contradict each other** in
   the plan: a reference held until completion would need a completion hook.
   Implemented:
   - `percpu_ref` covers the time spent *inside* the driver (including the
     PREFLUSH path, which runs via a workqueue);
   - for I/O that has already been handed over to a member, the teardown
     waits by freezing and unfreezing the member queue
     (`blk_mq_freeze_queue()`), i.e. without cost in the hot path.
5. **PREFLUSH with data needs a workqueue.** Inside `->submit_bio()`,
   BIOs that are passed on are only collected on `current->bio_list`; one
   cannot wait for the flushes there. Sequence: flush to all members →
   completion → workqueue → data BIO without PREFLUSH. Besides the empty
   flush, this is the only path with an allocation.
6. **FUA always reaches bio-based drivers**, even if the aggregate does not
   offer it. It is passed through with the data BIO; members without native
   FUA emulate it in the blk-mq flush machinery.
7. **`bio_check_ro()` only warns.** The block layer does not reliably reject
   write accesses to a read-only disk; the driver checks for itself.
8. **NOWAIT BIOs are not split by the block layer** (`-EAGAIN`).
   NOWAIT I/O across a chunk boundary therefore falls back to the blocking
   path of the caller. The same applies to md-raid0.
9. **`BLK_OPEN_RESTRICT_WRITES`** is set on the claim. With the boot
   parameter `bdev_allow_write_mounted=0`, the kernel then refuses foreign
   write opens of the members – even for root. Without the parameter, the
   restriction of variant A stated in the plan remains.
10. **scsi_debug:** all targets of a host share one store, so they behave
    like cloned disks. The topology test uses exactly that for duplicate
    detection; I/O tests use one host per disk.

## Breaking points in the window 6.12 … 7.4-rc

| Break | changed | Handling |
|---|---|---|
| `blk_mq_freeze_queue()` returns memalloc flags | after 6.12 | probe `freeze_memflags` → `revo_compat_drain_queue()` |
| `queue_limits.max_hw_wzeroes_unmap_sectors` | after 6.12 | probe `lim_wzeroes_unmap` → `revo_compat_clear_wzeroes_unmap()` |
| `crc32c()` moves from `<linux/crc32c.h>` (module `libcrc32c`) to `<linux/crc32.h>` | after 6.12 | `compat/revo_crc32c.h` with `__has_include` |
| `bio_split()` returns `ERR_PTR` instead of `NULL`/`BUG` | after 6.12 | `IS_ERR_OR_NULL()`, no switch needed |
| `alloc_workqueue()` warns without `WQ_PERCPU`/`WQ_UNBOUND` (`WQ_PERCPU` does not exist in 6.12) | 7.3 (noticed) | `WQ_UNBOUND`, present everywhere |

Probes are real compile attempts against the target kernel
(`driver/compat/probe.sh`), not `LINUX_VERSION_CODE` comparisons. Outside
`driver/compat/` there is no version-dependent code.

## Kernel symbols used

Complete list, generated from the built module: [SYMBOLS.txt](SYMBOLS.txt)
(`make -C driver symbols`). Exported symbols only. Dependencies at module
level: `scsi_mod` (`scsi_is_sdev_device`, `scsi_host_lookup`),
`scsi_transport_sas` (`scsi_is_sas_rphy`, for the PHY number), before 6.15
additionally `libcrc32c`.

## Variant B (members without `sd` devices) – result of the spike

**Feasible with a small, isolated mvsas patch; not part of 1.0.**

- In `mv_init.c`, mvsas uses the macro `LIBSAS_SHT_BASE`, which sets
  `.sdev_configure = sas_sdev_configure`. A patch would instead use
  `LIBSAS_SHT_BASE_NO_SLAVE_INIT` plus its own `sdev_configure` wrapper that
  sets `sdev->no_uld_attach = 1` for the OCZ IDs – the same mechanism as in
  `hpsa`, `mpt3sas`, `ipr`, `myrb`. Size: about 20 lines in one file.
- Costs as expected in the plan: (a) an mvsas built out of tree per kernel
  (in 6.12 the hook is still called `device_configure`, i.e. one more
  breaking point), (b) without `sd`, READ/WRITE/SYNCHRONIZE CACHE have to be
  built as passthrough requests by the driver itself – this replaces the
  entire current I/O path, (c) capacity, write cache and FUA detection, which
  `sd` provides today, would have to be reimplemented.
- Recommendation: do not pursue. The practical benefit (no accidental access
  to the members) is largely provided by variant A together with
  `bdev_allow_write_mounted=0` and the udev rule, without a fork.

There is deliberately no patch in `patches/`.
