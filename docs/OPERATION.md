# Operation: background and interface

Version 0.6 – development version. The step-by-step instructions are in
[INSTALL.md](INSTALL.md) (building, loading for a trial) and
[DEPLOYMENT.md](DEPLOYMENT.md) (installing, creating the drive, autostart,
recovery); this document covers background and details. What has been
tested on the card: [TESTS.md](TESTS.md).

## Principles

- Loading the module changes nothing and claims nothing.
- Members are claimed only by an explicit scan.
- A disk `/dev/revoN` is created only for a complete set with valid
  OpenRevo metadata – and always read-only at first.
- The members are written to only (a) by an explicit initialization and
  (b) by I/O on `/dev/revoN` after `revoctl rw`.
- mvsas remains unmodified and is never unloaded or blacklisted.

## States

| State | Meaning | Disk |
|---|---|---|
| `DISCOVERING` | card is currently being assembled | – |
| `VALIDATED` | topology complete and unambiguous, members claimed, no OpenRevo layout | – |
| `LOCKED` | incomplete/ambiguous topology or untrustworthy metadata; cause in `reason` | – |
| `READ_ONLY` | valid layout, every write access is rejected | yes |
| `ACTIVE` | like `READ_ONLY`, writing allowed | yes |
| `FAILED` → `QUIESCING` → `REMOVED` | member failed, or teardown | is removed |

`LOCKED` and `VALIDATED` keep the members claimed: nobody should mount a
partial set.

## Notes on the procedure

- After every load of the module the aggregate is read-only again.
- For the RevoDrive 3 X2, `--chunk-kib 512` is recommended: the card has
  high fixed costs per command, measured sequentially 965 MiB/s instead of
  526 MiB/s with the default of 128 KiB (see [PHASE0.md](PHASE0.md)).
  The chunk size can only be changed by `revoctl destroy` and a new
  `init`; the data of the array is lost in the process.
- If there is foreign data at the metadata locations (on the reference
  card: an md superblock at 4 KiB), `init` aborts and additionally requires
  `--overwrite-foreign`. The old array can no longer be assembled
  afterwards.
- `/dev/revo0` behaves like a normal disk (`revo0p1`, …).

## Interface without the tool

| Path | Purpose |
|---|---|
| `/sys/module/openrevo/parameters/scan` | write any value: search for cards |
| `/sys/module/openrevo/parameters/release` | write `revoN`: remove the aggregate |
| `/sys/class/openrevo/revoN/state`, `reason`, `topology`, `members`, `stats` | status |
| `/sys/class/openrevo/revoN/chunk_sectors`, `array_sectors`, `array_uuid`, `generation` | layout |
| `/sys/class/openrevo/revoN/writable` | `1`/`0` |
| `/sys/module/openrevo/parameters/destroy` | `revoN <array UUID>`: erase the metadata of a read-only, unused array and release the members |
| `/sys/class/openrevo/revoN/initialize` | `confirm=ERASE [chunk_kib=128]`; with foreign data at the metadata locations `confirm=ERASE-FOREIGN-METADATA` |

Module parameters at load time: `scan_on_load=1` (scan directly on load),
`test_mode=1` (for virtual tests only).

## Error behaviour

- No retry of its own. Errors of a member are passed to the caller
  unchanged; timeouts and resets remain with SCSI EH and libata.
- If a member disappears (hot unplug, `delete`, card failure), the
  aggregate is immediately marked dead, new I/Os fail, the remaining
  members are released. No degraded operation, no rebuild.
- RAID 0 has no redundancy: one defective member means data loss.
- SMART: per member via the visible `sd` devices
  (`smartctl -x /dev/sdX`); there are no aggregated values.

## Recovery without the module

See [DEPLOYMENT.md](DEPLOYMENT.md#reading-data-without-the-module): the layout
corresponds to `dm-striped` with offset 2048, the data is readable with
`dmsetup`.

## Known limitations (0.6)

- **No suspend/hibernate with this card.** The stock driver `mvsas` has no
  suspend/resume support (only `probe` and `remove`). Test on 2026-11-25
  with the array released, i.e. without OpenRevo being involved in the
  I/O: after 30 s of suspend-to-RAM the members looked unchanged
  (`running`, no kernel message), but the first read access to `/dev/sda`
  froze the machine completely; only a hard reset helped, the kernel log
  contains no trace. This affects the card under any driver (md/dm as
  well). Workaround: disable suspend/hibernate on the machine as long as
  the card is installed:
  `sudo systemctl mask sleep.target suspend.target hibernate.target hybrid-sleep.target suspend-then-hibernate.target`.
  Hibernate is untested and must be considered unsafe for the same reason.

- No DISCARD/TRIM, no WRITE ZEROES (the aggregate advertises neither).
- No I/O statistics on `revoN` (`iostat` shows zeros): the remap path
  deliberately has no completion hook. The members show their statistics.
- Error messages from higher layers may name the member (`sdX`) instead of
  `revoN` after the remap.
- NOWAIT I/O across a chunk boundary returns `EAGAIN` (block layer
  behaviour).
- No booting from `revoN`, no initramfs integration. Start at boot only
  via the explicitly enabled `openrevo.service`.
- `blkid`/`wipefs` do not recognise the members as in use.
- Members remain reachable for root via non-exclusive opens unless the
  system is booted with `bdev_allow_write_mounted=0`.
- Serial number/WWN are checked by `revo-inventory` in userspace; the
  kernel detects swapped or cloned members via the metadata identity.
- Only `1b85:1041` (four members) is enabled.
- Controller reset is untested.

## Permanent installation and start at boot

See [DEPLOYMENT.md](DEPLOYMENT.md) and
[packaging/README.md](../packaging/README.md). Without an explicit entry
made with `revoctl autostart`, nothing happens by itself at boot.
