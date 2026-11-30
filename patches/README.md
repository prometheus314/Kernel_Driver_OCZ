# patches/

Empty, and deliberately so. This is where the mvsas patch for variant B
(members without public `sd` devices) would live. The spike showed that the
patch would be small, but the follow-up costs would not; see
[docs/API-SPIKE.md](../docs/API-SPIKE.md), section "Variant B".

If a patch against kernel code is added after all, it belongs here in
kernel format (`git format-patch`, with `From:`, `Signed-off-by:` and the
origin in the text, e.g. `drivers/scsi/mvsas/mv_init.c` from Linux 7.0); see
[docs/PROVENANCE.md](../docs/PROVENANCE.md).
