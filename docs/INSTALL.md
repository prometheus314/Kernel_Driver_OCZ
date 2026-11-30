# Installation: prerequisites, building, loading for a trial

For permanent operation (DKMS, autostart, creating the drive) continue
afterwards with [DEPLOYMENT.md](DEPLOYMENT.md).

## Prerequisites

| | |
|---|---|
| Card | OCZ RevoDrive 3 X2 (PCI ID `1b85:1041`, four SSDs). Only this ID is enabled. |
| Kernel | 6.12 or newer. Built and tested against 6.12, 6.18, 7.0, 7.3 and 7.4-rc4; run on the card with Ubuntu 7.0.0-44. |
| Driver | `mvsas` must be driving the card (default). Do not blacklist it, do not unload it. |
| Packages | `build-essential`, kernel headers, `dkms`, `python3` |

```bash
sudo apt install build-essential linux-headers-$(uname -r) dkms python3
```

Check whether the card is detected (without root, read-only):

```bash
python3 tools/revo-inventory
```

The output must show four members and end with
`=> topology complete and unambiguous`. The device names (`sda`…`sdd`)
can differ on every machine and after every reboot; OpenRevo goes by the
port (PHY) on the card, not by the name.

> If the source tree is on a share without execute permissions (CIFS/SMB),
> invoke scripts with `sh …` or `python3 …`, as in this guide.

## Before first use: what is on the card?

Creating the drive destroys whatever was previously on the SSDs as an
array. Therefore look first:

```bash
sudo python3 tools/revo-inventory --signatures
```

For each member there is a line `wipefs: …`.

- `wipefs: (none)` – the SSDs are empty.
- `linux_raid_member` or something else – there is an old array or
  file system on them. **First clarify whether the data is still needed.**
  OpenRevo writes its metadata at 4 KiB, exactly where an mdadm superblock
  is located as well; in this case `revoctl init` refuses to work until it
  is explicitly allowed (`--overwrite-foreign`).

Deliberately removing an old mdadm array (check the names with
`revo-inventory` beforehand – these are the SSDs of the card, not the
system disk):

```bash
mkdir -p ~/revo-md-backup
for d in sda sdb sdc sdd; do
  sudo dd if=/dev/$d of=$HOME/revo-md-backup/$d-first-MiB.img bs=1M count=1
  sudo mdadm --zero-superblock /dev/$d
done
```

## Building

Everything at once, from the top-level directory:

```bash
make            # userspace tests, then the module (if kernel headers are present)
make check      # only the tests
make module     # only the module
```

Only the module:

```bash
make -C driver                        # against the running kernel
make -C driver KDIR=/path/to/kernel   # against a different kernel
```

The result is `driver/openrevo.ko`. Important:

- Always build via `make -C driver` (or the top-level `make`). The
  Makefile first runs small compile probes (`driver/compat/`) with which
  the driver adapts to the kernel version. A direct kbuild invocation
  (`make -C /lib/modules/…/build M=…`) skips this and fails.
- On a share without execute permissions, copy locally first:

  ```bash
  cp -r driver /tmp/openrevo-build && make -C /tmp/openrevo-build
  ```

- The messages "the compiler differs …" and "Skipping BTF generation" are
  harmless.
- Without kernel headers the module can be built against self-downloaded
  kernel sources and tested in User Mode Linux, see
  [TESTS.md](TESTS.md).

## Loading for a trial

For trying it out; for permanent operation see
[DEPLOYMENT.md](DEPLOYMENT.md).

```bash
sudo insmod /tmp/openrevo-build/openrevo.ko   # does nothing yet
sudo python3 tools/revoctl scan               # claims the four SSDs, writes nothing
python3 tools/revoctl status
sudo python3 tools/revoctl release revo0      # release the SSDs again
sudo rmmod openrevo
```

Loading alone changes nothing. Only `scan` claims the SSDs exclusively and
reads two metadata blocks from each. Writing happens only on `init`
([DEPLOYMENT.md](DEPLOYMENT.md#creating-the-drive)) and later through normal
use of the drive.
