# OpenRevo

Linux kernel module that combines the four SSDs of an OCZ RevoDrive PCIe
card into **one** drive, `/dev/revo0` (striping, like RAID 0). The hardware
is still driven by the unmodified in-kernel driver `mvsas`; OpenRevo sits on
top of it. The project also contains the tools `revoctl` and
`revo-inventory` and the DKMS, systemd and udev files for permanent use.

**Status: version 0.6.0, development version.** Installed and tested on a
RevoDrive 3 X2 (reading, writing, file system, reboot), but without
long-term experience. What is tested and what is not is listed in
[docs/TESTS.md](docs/TESTS.md).

> **Three things first**
>
> 1. **No redundancy.** If one of the four SSDs fails, all data on the drive
>    is lost. Do not store anything that does not exist somewhere else.
> 2. **No suspend or hibernate.** After waking up, the machine freezes on
>    the first access to the card. Disable suspend, see
>    [docs/DEPLOYMENT.md](docs/DEPLOYMENT.md#no-suspend).
> 3. **Never use the individual SSDs (`sda`…`sdd`) directly** while an
>    OpenRevo drive lives on them: no `mkfs`, `mdadm`, `wipefs`, `dd` or
>    partitioning on the members.

## Build and install

Requirements: OCZ RevoDrive 3 X2 (PCI ID `1b85:1041`), kernel 6.12 or
newer, `mvsas` loaded, and the packages below.

```bash
sudo apt install build-essential linux-headers-$(uname -r) dkms python3
```

Two commands, run from the top of the source tree:

```bash
make                 # userspace tests, then the module for the running kernel
sudo make install    # DKMS module, tools, systemd unit, udev rule
```

`make` is a check that the tree builds and the tests pass; it is not a
precondition. `sudo make install` alone is enough, because DKMS builds the
module itself and rebuilds it for every new kernel. Installing loads
nothing, enables nothing and touches no disk.

| Command | Effect |
|---|---|
| `make` | layout and tool tests, then `driver/openrevo.ko` (skipped with a note if there are no kernel headers) |
| `make check` | tests only, no kernel headers needed |
| `make module` | module only |
| `make KDIR=/path/to/kernel/build` | build against another kernel |
| `sudo make install` | install or update (`packaging/install.sh`) |
| `sudo make install-udev` | the same, plus the optional udev rules |
| `sudo make uninstall` | remove everything again; `/etc/openrevo` is kept |
| `make clean` | remove build products |

If the source tree is on a share without execute permission (CIFS/SMB),
call scripts as `sh …` or `python3 …`, as this document does.

## First use

```bash
python3 tools/revo-inventory                 # card detected? (read-only)
sudo modprobe openrevo && sudo revoctl scan  # claim the SSDs, writes nothing
sudo revoctl init revo0 --backup-dir ~/revo-backup --chunk-kib 512
sudo revoctl rw revo0                        # make /dev/revo0 writable
```

`revoctl init` overwrites the metadata areas of the SSDs. Check the
existing signatures first ([docs/INSTALL.md](docs/INSTALL.md)). Starting the
drive at boot is described in
[docs/DEPLOYMENT.md](docs/DEPLOYMENT.md#autostart-on-every-reboot).

## Tests without the card and without root

```bash
make check                                   # layout and tool tests
sh ci/matrix.sh 6.12.119                     # module tests in User Mode Linux
```

`ci/matrix.sh` downloads the kernel sources from kernel.org into
`~/.cache/openrevo`.

## Documentation

| Document | Content |
|---|---|
| [docs/INSTALL.md](docs/INSTALL.md) | requirements, checking the card, building, loading for a trial |
| [docs/DEPLOYMENT.md](docs/DEPLOYMENT.md) | DKMS, creating the drive, autostart, suspend, safe use, commands, troubleshooting, rescue, removal |
| [docs/OPERATION.md](docs/OPERATION.md) | principles, states, sysfs interface, behaviour on errors, limitations |
| [docs/TESTS.md](docs/TESTS.md) | tests, kernel matrix, measurements, what is not tested |
| [docs/ORIENTATION.md](docs/ORIENTATION.md) | directories, source files, entry points, typical changes |
| [docs/PROVENANCE.md](docs/PROVENANCE.md) | origin of the code, models it follows |
| [docs/LAYOUT.md](docs/LAYOUT.md) | on-disk format |
| [docs/API-SPIKE.md](docs/API-SPIKE.md) | kernel interfaces used, compat layer, variant B |
| [docs/PHASE0.md](docs/PHASE0.md) | inventory and measurements on the card |
| [docs/WORKLOG.md](docs/WORKLOG.md) | chronological log of the work |
| [packaging/README.md](packaging/README.md) | files of the permanent installation |
| [CHANGELOG.md](CHANGELOG.md) | changes per version |
| [OCZ_PLAN.md](OCZ_PLAN.md) | the plan the project was built from |

## AI-assisted development

This project was developed with the assistance of AI tools. Design, code,
tests and documentation were produced with AI support and reviewed and
tested by the maintainers, including on the real hardware named above.

## License

GPL-2.0-only, see [COPYING](COPYING) and [LICENSES/GPL-2.0](LICENSES/GPL-2.0).
Copyright (C) 2026 Melowsyne Unipessoal Lda. The code is an independent
implementation; the models it follows and its relation to kernel code are
listed in [docs/PROVENANCE.md](docs/PROVENANCE.md).

In accordance with sections 11 and 12 of the GPL-2.0, the software is
provided without warranty and without liability. **Use it at your own
risk:** OpenRevo is a stripe set without RAID protection; a fault in the
hardware or in the driver can destroy all data on the drive.
