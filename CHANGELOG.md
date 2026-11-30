# Changes

What has changed in the code. The course of events with all measurements and
interventions on the machine is in [docs/WORKLOG.md](docs/WORKLOG.md).

## Unreleased

### Licence and publication

- Licence explicitly **GPL-2.0-only**: `COPYING` (short preamble and
  GPL-2.0 text) next to `LICENSES/GPL-2.0`; SPDX lines changed from
  `GPL-2.0` to `GPL-2.0-only` and added to all source, script and
  configuration files (including `packaging/dkms.conf`,
  `ci/uml.config`), each with `Copyright (C) 2026 Melowsyne Unipessoal Lda`.
- `MODULE_AUTHOR("Melowsyne Unipessoal Lda")`; `MODULE_LICENSE("GPL")`
  unchanged.
- Provenance of the code checked and recorded in
  [docs/PROVENANCE.md](docs/PROVENANCE.md): own implementation, no code
  taken over.
- Documentation restructured: short README, separate documents
  `docs/INSTALL.md`, `docs/DEPLOYMENT.md`, `docs/ORIENTATION.md`,
  `docs/PROVENANCE.md`; `docs/OPERATION.md` cut down to background.

### Build and tests

- Top-level `Makefile`: `make` runs the layout and tool tests and then
  builds the module if kernel headers are present; `make check`,
  `make module`.
- `ci/matrix.sh` runs the userspace tests before the kernel matrix.
- `sudo make install`, `make install-udev` and `make uninstall` call
  `packaging/install.sh`: building and installing in two commands.
- README in English, with a note on the AI-assisted development.
- All documents translated to English; `docs/BETRIEB.md`,
  `docs/HERKUNFT.md`, `docs/ORIENTIERUNG.md` and `docs/PROTOKOLL.md` renamed
  to `docs/OPERATION.md`, `docs/PROVENANCE.md`, `docs/ORIENTATION.md` and
  `docs/WORKLOG.md`.
- Test data: real array UUID in `tests/tools/test_revoctl.py` replaced by a
  placeholder.

## 0.6.0 – 2026-11-25

First version that ran on the real card. All items are consequences of
findings on the hardware.

### New

- **Protection of foreign metadata.** If there is foreign data at the
  locations where OpenRevo writes its superblocks (e.g. an md superblock at
  4 KiB), the kernel demands `confirm=ERASE-FOREIGN-METADATA` instead of
  `ERASE`, and `revoctl init` aborts without `--overwrite-foreign`. Reason:
  the reference card held an old mdadm array.
- **`revoctl destroy`** (module parameter `destroy`): erases the metadata
  of a write-protected, unopened array after the array UUID has been entered
  and releases the members. Needed to change the chunk size.
- **`tools/revo-verify-read`**: read-only comparison of `/dev/revoN` with
  the members according to the documented layout.
- **Permanent installation:** `packaging/install.sh` (DKMS, tools,
  systemd unit), `openrevo.service`, `revoctl autostart | up | down`,
  configuration in `/etc/openrevo/arrays.conf` by array UUID.
- **udev rule `60-openrevo-storage.rules`:** creates `/dev/disk/by-uuid`,
  `by-label` and `by-id/openrevo-<UUID>`. Without it an fstab entry with
  `UUID=` waits in vain at boot.
- `revo-baseline -m`: variation of queue depth and request size.

### Fixed

- `revo-baseline` created its reference mapping starting at sector 0; an old
  md superblock became visible in it, mdadm put `md0` on top of it, the
  mapping stayed in place. Now starting at 1 MiB like OpenRevo, with a loud
  error message and a check for leftovers.
- `revo-verify-read` compared buffered and, after write accesses through
  the array, reported stale data from the page cache of the members as a
  mismatch. Now with `O_DIRECT`.

### Known

- No suspend with this card (`mvsas` has no resume routine), see
  [docs/OPERATION.md](docs/OPERATION.md).
- With 128 KiB chunks and high queue depth slower than dm-striped
  (presumably `REQ_NOMERGE` after the split), see
  [docs/PHASE0.md](docs/PHASE0.md). Recommended: 512 KiB chunks.

## 0.5.0 – 2026-11-24

First complete implementation of the plan (phases 0–4 virtual, 6 prepared):
kernel module with layout library, discovery, exclusive claim, metadata,
state machine, I/O path with flush/FUA, error and removal paths;
compat layer with compile probes; tools `revo-inventory`, `revoctl`,
`revo-baseline`; tests (layout in userspace and as KUnit, inventory against
simulated sysfs, 19 module tests in User Mode Linux with KASAN and lockdep);
kernel matrix 6.12, 6.18, 7.0, 7.3 and mainline.
