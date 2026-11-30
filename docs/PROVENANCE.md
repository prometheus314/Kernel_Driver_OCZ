# Provenance of the code

As of 2026-11-27. Result of a review of the source code, comments,
symbol names, `docs/SYMBOLS.txt`, `patches/` and the Git history.

## Result

OpenRevo is an **independent reimplementation**. No driver was adapted and
no code was taken over from any other project.
"Rebuilding the original OCZ driver" ([OCZ_PLAN.md](../OCZ_PLAN.md),
section 1) means a **functional** replica: one drive per card again, but
with its own code and its own data format.

All files are under GPL-2.0-only with the copyright of Melowsyne
Unipessoal Lda. There are no third-party copyright notices that would have
to be preserved, and no file that would need a modification notice under
GPL-2.0 §2a.

## Models and references

| Source | Relation | taken over? |
|---|---|---|
| Original driver by OCZ (VCA, proprietary) | functional model: one drive per card | no. Source code and data format are not available; OpenRevo is explicitly not VCA-compatible ([LAYOUT.md](LAYOUT.md)) |
| `drivers/scsi/mvsas/` (Linux) | drives the card, remains unchanged; reading reference for PCI ID, host template and topology | no. Only the PCI ID `1b85:1041` (a fact, not code) |
| `drivers/md/raid0.c` (Linux) | model for the structure of the I/O path: rewrite the BIO in place and pass it on, limits via the stacking helpers | no. Same kernel API, own code (comment in `driver/revo_io.c`) |
| `drivers/md/dm-stripe.c` (Linux) | same mapping formula, so that the data is readable without OpenRevo; reference in the tests | no. The formula is given in [LAYOUT.md](LAYOUT.md) |
| KUnit, CRC-32C (Linux) | the driver calls `crc32c()` and KUnit; `tests/unit/shim/` reproduces both independently for userspace | no |

## How it was checked

- Source code and comments searched for copyright lines, "based on",
  "derived" and similar notices: no match except the reference to the
  model `raid0.c`.
- All lines of `driver/` compared mechanically against Linux 6.12.119
  (`drivers/md`, `drivers/block`, `block`, `drivers/scsi`, `lib`,
  `drivers/nvme`): matching sequences of three lines exist only in
  `#include` blocks and individual API calls such as
  `bio = bio_split_to_limits(bio);`.
- `docs/SYMBOLS.txt`: exclusively exported kernel symbols, no
  copied helper functions.
- Git history: the first commit adds the module with today's structure;
  there was never a copy of mvsas in the repository. An mvsas fork was
  planned in an earlier version of the plan and was dropped
  ("No mvsas fork any more", OCZ_PLAN.md).
- `patches/` is empty. The possible mvsas patch for variant B is only
  described ([API-SPIKE.md](API-SPIKE.md)), not written.

## If kernel code is taken over after all

- Leave the copyright lines and SPDX identifier of the source unchanged
  and add your own line.
- State in the file header: the source with its Linux version ("Based on
  drivers/md/raid0.c from Linux 7.0, Copyright …") and who changed what
  and when (GPL-2.0 §2a).
- Put patches against kernel code into `patches/` in kernel format
  (`git format-patch`, `From:`, `Signed-off-by:`, origin in the text).
- Update this file.
