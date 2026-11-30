# OpenRevo v1 – on-disk data layout of the members

Status: format fixed for 0.5. Implementation: `driver/revo_layout.[ch]`,
tests: `driver/revo_layout_test.c` (KUnit and userspace).

The format is **not** the original OCZ VCA layout and claims no
compatibility with it. Old data is never interpreted as an OpenRevo layout:
without a valid magic and checksum a member is considered "without layout".

## Partitioning of a member

All values in 512-byte sectors.

| Area | Sector | Byte offset | Contents |
|---|---|---|---|
| unused | 0–7 | 0 | left untouched (no MBR/GPT conflict) |
| superblock, primary | 8–15 | 4 KiB | 4096 bytes |
| reserved | 16–1023 | 8 KiB | for later format versions |
| superblock, backup | 1024–1031 | 512 KiB | 4096 bytes, identical except for `copy` |
| reserved | 1032–2047 | | |
| data | from 2048 | 1 MiB | `member_data_sectors`, multiple of the chunk size |

Caution: the md superblock version 1.2 is also located at 4 KiB. A member
cannot be an md member and an OpenRevo member at the same time;
initialization over an md superblock requires a separate confirmation.

The remainder behind the data area (less than one chunk) stays unused.

## Superblock (little endian, 4096 bytes)

| Offset | Size | Field | Meaning |
|---|---|---|---|
| 0 | 8 | `magic` | ASCII `OPENREVO` |
| 8 | 4 | `version` | 1 |
| 12 | 4 | `sb_size` | 4096 |
| 16 | 16 | `array_uuid` | random, the same on all members |
| 32 | 16 | `member_uuid` | random, unique per member |
| 48 | 4 | `nr_members` | 2–8 |
| 52 | 4 | `member_index` | position in the stripe, 0 … `nr_members`−1 |
| 56 | 4 | `chunk_sectors` | power of two, 8 … 8192 (4 KiB … 4 MiB) |
| 60 | 4 | `copy` | 0 = primary, 1 = backup |
| 64 | 8 | `data_offset` | 2048; ≥ 1032 and 1 MiB aligned |
| 72 | 8 | `member_data_sectors` | usable sectors per member |
| 80 | 8 | `array_sectors` | `nr_members × member_data_sectors` |
| 88 | 8 | `generation` | ≥ 1; always 1 in v1 |
| 96 | 8 | `member_dev_sectors` | device size at initialization |
| 104 | 3988 | reserved | 0 |
| 4092 | 4 | `csum` | CRC-32C (Castagnoli, initial value ~0, final inversion) over bytes 0–4091 |

**Detectability by other tools:** magic `OPENREVO` at byte offset 4096
(and 524288). Until a libblkid patch exists, `blkid`/`wipefs` show the
members as empty – a known limitation. `tools/revo-inventory
--signatures` checks the magic.

## Mapping

For `N` members, chunk `C = 2^s`, logical sector `L`:

```text
chunk_index   = L >> s
member        = chunk_index % N            (N power of two: chunk_index & (N-1))
member_sector = ((chunk_index / N) << s) + (L & (C-1))
device sector = data_offset + member_sector
```

Identical to `dm-striped` with `N`, `C` and offset 2048 per device – this is
the reference for the tests and at the same time the emergency access
without the module (see OPERATION.md).

## Validation

For each member both copies are read:

- both valid and equal → used;
- exactly one valid → used, warning ("degraded");
- no magic at either location → member is empty;
- anything else (checksum, unknown version, implausible fields, two
  valid but different copies, device smaller than the layout) → not
  trustworthy.

An array is only activated if **all** members found are valid and match
each other: same `array_uuid`, geometry and `generation`,
`nr_members` = number of members found, every index exactly once, every
`member_uuid` exactly once (detects cloned disks). The order then comes
exclusively from `member_index`, not from port or device name.

If all members are empty, the card is `VALIDATED` (can be initialized). Any
mixture leads to `LOCKED`.
