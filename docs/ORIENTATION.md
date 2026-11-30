# Finding your way around the repository

What lives where, where to start reading, and what to do for typical changes.

## Directories

| Path | Contents |
|---|---|
| `driver/` | Kernel module `openrevo.ko` |
| `driver/compat/` | Compat layer: one wrapper per breaking point of the kernel API, compile probes (`probe.sh`, `probes/`) |
| `tools/` | Userspace tools: `revoctl`, `revo-inventory`, `revo-verify-read` (Python), `revo-baseline` (shell) |
| `packaging/` | `install.sh`, DKMS configuration, systemd unit, udev rules ([details](../packaging/README.md)) |
| `tests/unit/` | Layout tests as an ordinary program, with shims instead of kernel headers |
| `tests/tools/` | Tests of the tools against simulated sysfs trees |
| `tests/virtual/` | Module tests (`run.py`) and init script for User Mode Linux |
| `ci/` | Fetch kernel sources, build the UML kernel, kernel matrix |
| `.github/workflows/` | GitHub workflow (not run so far) |
| `docs/` | Documentation, see [README](../README.md#documentation) |
| `patches/` | empty, for a possible mvsas patch (variant B) |
| `baseline-*/` | Measurement data of the baseline runs on the card |
| `OCZ_PLAN.md` | the plan the project was built from |
| `CHANGELOG.md` | Changes per version |

## Source files of the module

| File | Purpose |
|---|---|
| `revo.h` | shared structures (`struct revo_card`, members, states), `REVO_VERSION` |
| `revo_core.c` | card object, state machine, scan, claim, initialisation, module parameters, `module_init`/`module_exit` |
| `revo_discovery.c` | topology: which block devices belong to which card, on which PHY; PCI whitelist; test providers (scsi_debug, manual list) |
| `revo_layout.c`, `revo_layout.h` | stripe geometry, mapping sector → member, superblock format and validation; pure functions without kernel dependencies |
| `revo_layout_test.c` | layout tests, as KUnit in the module and unchanged in userspace |
| `revo_io.c` | I/O path (`revo_submit_bio`), flush/PREFLUSH, split fallback; reading and writing the metadata |
| `revo_block.c` | gendisk `/dev/revoN` and queue limits |
| `revo_recovery.c` | failure of a member, quiesce, teardown, `destroy` |
| `revo_sysfs.c` | `/sys/class/openrevo/revoN/` (status, `writable`, `initialize`) |
| `compat/revo_compat.h`, `compat/revo_crc32c.h` | wrappers for API differences between 6.12 and newer kernels |
| `Makefile`, `Kbuild` | build: probes first, then kbuild |

## Entry points

- **Module:** `revo_init()` in `driver/revo_core.c`; after that nothing
  happens until someone writes to `/sys/module/openrevo/parameters/scan`.
- **I/O:** `revo_submit_bio()` in `driver/revo_io.c`.
- **Operation:** `main()` in `tools/revoctl`, one function
  `cmd_<command>()` per command; it only writes to the sysfs interface
  ([OPERATION.md](OPERATION.md#interface-without-the-tool)).
- **Installation:** `packaging/install.sh`, at boot
  `packaging/openrevo.service` → `revoctl up`.
- **Tests:** top-level `Makefile` (`make check`), `ci/matrix.sh`,
  `tests/virtual/run.py` (functions `t_*`).

## Typical changes

| Task | What to do |
|---|---|
| new version | `REVO_VERSION` in `driver/revo.h`, `PACKAGE_VERSION` in `packaging/dkms.conf`, section in `CHANGELOG.md` |
| additional card model | `revo_pci_ids[]` in `driver/revo_discovery.c` (number of members in `driver_data`), `SUPPORTED` in `tools/revo-inventory`; enable only after testing on real hardware |
| new breaking point of the kernel API | probe `driver/compat/probes/<name>.c` (sets `REVO_HAVE_<NAME>`), wrapper in `compat/revo_compat.h`; no version-dependent code outside `compat/`; table in [API-SPIKE.md](API-SPIKE.md) |
| change to the data format | `revo_layout.[ch]`, tests in `revo_layout_test.c`, [LAYOUT.md](LAYOUT.md); a new format version instead of a silent change |
| new module test | function `t_<name>` in `tests/virtual/run.py`, table in [TESTS.md](TESTS.md) |
| new `revoctl` command | `cmd_<name>()` and parser in `tools/revoctl`, test in `tests/tools/` |
| adopting kernel code | rules in [PROVENANCE.md](PROVENANCE.md#if-kernel-code-is-taken-over-after-all) |

New source files start with the SPDX line in kernel syntax and the
copyright line, e.g. for `.c`:

```c
// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2026 Melowsyne Unipessoal Lda
 *
 * OpenRevo - <purpose of the file>.
 */
```
