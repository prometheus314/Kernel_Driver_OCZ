#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (C) 2026 Melowsyne Unipessoal Lda
"""
OpenRevo virtual test suite.

Exercises the kernel module on virtual block devices only: loop devices over
files in a work directory, scsi_debug hosts and device-mapper targets. It
never looks at a real disk. Needs root, because it loads a module and creates
block devices; ci/uml.sh runs it inside User Mode Linux, where "root" is an
unprivileged host process.

Do not run this on a machine with a real RevoDrive attached unless you mean
to: it loads the module with test_mode=1 (it does not scan PCI, though).
"""

import argparse
import errno
import hashlib
import mmap
import os
import random
import re
import subprocess
import sys
import threading
import time
import traceback

SECTOR = 512
DATA_OFFSET = 2048              # sectors
SB_PRIMARY = 8 * SECTOR         # bytes
SB_BACKUP = 1024 * SECTOR
SB_SIZE = 4096
PARAMS = "/sys/module/openrevo/parameters/"
CLASS = "/sys/class/openrevo/"

BAD_KMSG = re.compile(
    r"BUG:|WARNING:|KASAN|UBSAN|Oops|general protection|"
    r"possible (circular|recursive) locking|inconsistent lock state|"
    r"sleeping function called|blocked for more than|"
    r"ODEBUG|list_(add|del) corruption|refcount_t|percpu ref .* <= 0")


class Fail(Exception):
    pass


def check(cond, msg):
    if not cond:
        raise Fail(msg)


def sh(*cmd, ok=(0,)):
    res = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                         text=True)
    if res.returncode not in ok:
        raise Fail("%s -> %d: %s" % (" ".join(cmd), res.returncode,
                                     res.stdout.strip()))
    return res.stdout


def read(path):
    with open(path) as f:
        return f.read().strip()


def write(path, value):
    """Write to sysfs; returns 0 or the errno."""
    try:
        fd = os.open(path, os.O_WRONLY)
    except OSError as e:
        return e.errno
    try:
        os.write(fd, value.encode())
        return 0
    except OSError as e:
        return e.errno
    finally:
        os.close(fd)


def wait_for(cond, what, timeout=30.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        if cond():
            return
        time.sleep(0.05)
    raise Fail("timeout waiting for " + what)


class Kmsg:
    """Incremental reader of the kernel log."""

    def __init__(self):
        self.fd = os.open("/dev/kmsg", os.O_RDONLY | os.O_NONBLOCK)
        self.drain()

    def drain(self):
        lines = []
        while True:
            try:
                rec = os.read(self.fd, 8192)
            except BlockingIOError:
                break
            except OSError as e:
                if e.errno == errno.EPIPE:      # overwritten records
                    continue
                raise
            lines.append(rec.decode(errors="replace").split(";", 1)[-1]
                         .split("\n", 1)[0])
        return lines


class Env:
    def __init__(self, args):
        self.module = args.module
        self.modprobe = ["modprobe"]
        if args.modules_dir:
            self.modprobe += ["-d", args.modules_dir]
        self.pending_log = []
        self.sdebug_loaded = False
        self.work = args.workdir
        self.kmsg = Kmsg()
        self.loops = []
        self.files = []
        self.dms = []
        self.mounted = None
        self.seq = 0
        os.makedirs(self.work, exist_ok=True)

    # -- module ----------------------------------------------------------
    def load(self, **params):
        opts = ["test_mode=1"] + ["%s=%s" % kv for kv in params.items()]
        sh("insmod", self.module, *opts)

    def take_log(self):
        """Kernel messages since the last call; kept for the final check."""
        lines = self.kmsg.drain()
        self.pending_log += lines
        return lines

    def unload(self):
        if os.path.isdir("/sys/module/openrevo"):
            sh("rmmod", "openrevo")

    def param(self, name, value):
        return write(PARAMS + name, value)

    def cards(self):
        return sorted(os.listdir(CLASS)) if os.path.isdir(CLASS) else []

    def attr(self, card, name):
        return read(CLASS + card + "/" + name)

    def set_attr(self, card, name, value):
        return write(CLASS + card + "/" + name, value)

    def stats(self, card):
        return dict((k, int(v)) for k, v in
                    (l.split() for l in self.attr(card, "stats").splitlines()))

    def card_by_topology(self, topo):
        found = [c for c in self.cards() if self.attr(c, "topology") == topo]
        check(len(found) == 1, "%d cards with topology %s" % (len(found), topo))
        return found[0]

    def describe(self, card):
        return "%s: %s (%s)" % (card, self.attr(card, "state"),
                                self.attr(card, "reason"))

    def assemble(self, devs, expect_errno=0):
        rc = self.param("test_manual", " ".join(devs))
        check(rc == expect_errno, "test_manual -> errno %d" % rc)
        if rc:
            return None
        rdev = os.stat(devs[0]).st_rdev
        return self.card_by_topology("manual-%d:%d" % (os.major(rdev),
                                                       os.minor(rdev)))

    def activate(self, card, chunk_kib=128, writable=True):
        """Initialise a blank card and wait for its disk."""
        check(self.attr(card, "state") == "VALIDATED",
              "blank set is " + self.describe(card))
        rc = self.set_attr(card, "initialize",
                           "confirm=ERASE chunk_kib=%d" % chunk_kib)
        check(rc == 0, "initialize -> errno %d, %s" % (rc, self.describe(card)))
        check(self.attr(card, "state") == "READ_ONLY", self.describe(card))
        if writable:
            check(self.set_attr(card, "writable", "1") == 0, "writable=1 failed")
            check(self.attr(card, "state") == "ACTIVE", self.describe(card))
        wait_for(lambda: os.path.exists("/dev/" + card), "/dev/" + card)
        return "/dev/" + card

    def make_array(self, devs, chunk_kib=128, writable=True):
        card = self.assemble(devs)
        self.activate(card, chunk_kib, writable)
        return card

    def release(self, card, expect_errno=0):
        rc = self.param("release", card)
        check(rc == expect_errno, "release %s -> errno %d" % (card, rc))

    # -- virtual devices -------------------------------------------------
    def loop(self, size_mb):
        self.seq += 1
        path = os.path.join(self.work, "member%d.img" % self.seq)
        with open(path, "wb") as f:
            f.truncate(size_mb << 20)
        dev = sh("losetup", "--find", "--show", path).strip()
        self.loops.append(dev)
        self.files.append(path)
        return dev

    def backing(self, dev):
        return self.files[self.loops.index(dev)]

    def dm_create(self, name, table):
        sh("dmsetup", "create", name, "--noudevsync", "--table", table)
        self.dms.append(name)
        return "/dev/mapper/" + name

    def dm_reload(self, name, table):
        sh("dmsetup", "suspend", "--noudevsync", name)
        sh("dmsetup", "load", name, "--table", table)
        sh("dmsetup", "resume", "--noudevsync", name)

    def dm_remove(self, name):
        sh("dmsetup", "remove", "--noudevsync", "--retry", name)
        self.dms.remove(name)

    SDEBUG = "/sys/bus/pseudo/drivers/scsi_debug/"

    def scsi_debug_load(self, hosts, targets):
        """
        Add scsi_debug hosts with `targets` disks each. All disks of one
        host share one RAM store (they behave like clones of each other);
        independent disks need one host per disk.
        """
        if not os.path.isdir(self.SDEBUG):
            sh(*self.modprobe, "scsi_debug", "add_host=0", "per_host_store=1",
               "dev_size_mb=16")
            self.sdebug_loaded = True
        check(self.scsi_debug_hosts() == [], "stale scsi_debug hosts")
        for name, value in (("per_host_store", "1"), ("num_tgts", targets),
                            ("add_host", hosts)):
            rc = write(self.SDEBUG + name, str(value))
            check(rc == 0, "scsi_debug %s=%s -> errno %d" % (name, value, rc))

        def hosts_ready():
            found = self.scsi_debug_hosts()
            return len(found) == hosts and all(
                len(self.host_disks(h)) == targets for h in found)
        wait_for(hosts_ready, "scsi_debug disks")
        # scsi_debug recycles the stores of removed hosts including their
        # contents; start every test from blank disks.
        for host in self.scsi_debug_hosts():
            for disk in self.host_disks(host).values():
                check(read("/sys/block/%s/device/model" % disk)
                      == "scsi_debug", "%s is not a scsi_debug disk" % disk)
                zero_device("/dev/" + disk)
        return self.scsi_debug_hosts()

    def scsi_debug_unload(self):
        if not os.path.isdir(self.SDEBUG):
            return
        nr = len(self.scsi_debug_hosts())
        if nr:
            write(self.SDEBUG + "add_host", str(-nr))
            wait_for(lambda: not self.scsi_debug_hosts(), "scsi_debug removal")
        if self.sdebug_loaded:
            sh("rmmod", "scsi_debug")
            self.sdebug_loaded = False

    def independent_scsi_disks(self, nr):
        """`nr` SCSI disks with separate stores: one host each."""
        hosts = self.scsi_debug_load(nr, 1)
        return ["/dev/" + self.host_disks(h)[0] for h in hosts]

    def scsi_debug_hosts(self):
        base = "/sys/class/scsi_host/"
        return sorted(int(h[4:]) for h in os.listdir(base)
                      if read(base + h + "/proc_name") == "scsi_debug")

    def host_disks(self, host):
        """Disks of a SCSI host as {target id: 'sdX'}."""
        disks = {}
        base = "/sys/class/scsi_host/host%d/device/" % host
        for tgt in os.listdir(base):
            if not tgt.startswith("target"):
                continue
            for sdev in os.listdir(base + tgt):
                blk = base + tgt + "/" + sdev + "/block"
                if os.path.isdir(blk):
                    disks[int(sdev.split(":")[2])] = os.listdir(blk)[0]
        return disks

    def assemble_host(self, host, expected):
        rc = self.param("test_scsi_host", "%d %d" % (host, expected))
        check(rc == 0, "test_scsi_host -> errno %d" % rc)
        return self.card_by_topology("scsi-host%d" % host)

    # -- cleanup ---------------------------------------------------------
    def cleanup(self):
        """Best effort; returns problems instead of raising."""
        problems = []

        def step(fn, *a):
            try:
                fn(*a)
            except Exception as e:          # noqa: keep cleaning up
                problems.append("%s: %s" % (fn.__name__, e))

        if self.mounted:
            step(sh, "umount", self.mounted)
            self.mounted = None
        for card in self.cards():
            step(self.release, card)
        step(self.unload)
        for name in list(self.dms):
            step(self.dm_remove, name)
        step(self.scsi_debug_unload)
        for dev in self.loops:
            step(sh, "losetup", "-d", dev)
        for path in self.files:
            step(os.unlink, path)
        self.loops, self.files = [], []
        return problems


# -- data helpers ---------------------------------------------------------

def dev_size(path):
    fd = os.open(path, os.O_RDONLY)
    try:
        return os.lseek(fd, 0, os.SEEK_END)
    finally:
        os.close(fd)


def zero_device(path):
    size = dev_size(path)
    fd = os.open(path, os.O_WRONLY)
    try:
        block = bytes(1 << 20)
        for off in range(0, size, len(block)):
            os.pwrite(fd, block[:size - off], off)
        os.fsync(fd)
    finally:
        os.close(fd)


def read_all(path, direct=True):
    size = dev_size(path)
    fd = os.open(path, os.O_RDONLY | (os.O_DIRECT if direct else 0))
    out = bytearray()
    try:
        buf = mmap.mmap(-1, 1 << 20)
        while len(out) < size:
            n = os.preadv(fd, [buf], len(out))
            check(n > 0, "short read on %s at %d" % (path, len(out)))
            out += buf[:n]
    finally:
        os.close(fd)
    return out


def pwrite_direct(fd, data, offset):
    buf = mmap.mmap(-1, len(data))
    buf.write(data)
    done = os.pwritev(fd, [buf], offset)
    check(done == len(data), "short direct write")


def random_writes(path, image, rng, count, max_len=1 << 21, align=SECTOR):
    """Write random extents through `path` and mirror them in `image`."""
    size = len(image)
    fd_d = os.open(path, os.O_RDWR | os.O_DIRECT)
    fd_b = os.open(path, os.O_RDWR)
    try:
        for i in range(count):
            length = rng.randrange(1, max_len // align + 1) * align
            off = rng.randrange(0, (size - length) // align + 1) * align
            data = rng.randbytes(length)
            if i % 3:
                pwrite_direct(fd_d, data, off)
            else:
                check(os.pwrite(fd_b, data, off) == length, "short write")
                if i % 2:
                    os.fsync(fd_b)
            image[off:off + length] = data
        # first and last sectors explicitly
        for off in (0, size - SECTOR):
            data = rng.randbytes(SECTOR)
            pwrite_direct(fd_d, data, off)
            image[off:off + SECTOR] = data
        os.fsync(fd_b)
    finally:
        os.close(fd_d)
        os.close(fd_b)


def striped_table(devs, chunk_sectors, array_sectors):
    return "0 %d striped %d %d %s" % (
        array_sectors, len(devs), chunk_sectors,
        " ".join("%s %d" % (d, DATA_OFFSET) for d in devs))


def file_digest(path, skip=0):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        f.seek(skip)
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def is_claimed(dev):
    try:
        os.close(os.open(dev, os.O_RDONLY | os.O_EXCL))
        return False
    except OSError as e:
        return e.errno == errno.EBUSY


# -- tests ----------------------------------------------------------------

def t_kunit_layout(env):
    """The layout tests pass inside the kernel (KUnit, at module load)."""
    env.load()
    log = "\n".join(env.take_log())
    if "openrevo_layout" not in log:
        return "SKIP: kernel without KUnit (run 'make -C tests/unit check')"
    check(re.search(r"^\s*ok \d+ openrevo_layout", log, re.M),
          "KUnit suite openrevo_layout did not pass")
    m = re.search(r"# openrevo_layout: pass:(\d+) fail:(\d+)", log)
    check(m and m.group(2) == "0", "KUnit failures")
    return "%s KUnit cases passed" % m.group(1)


def t_load_is_inert(env):
    """Loading the module and scanning claims nothing here."""
    devs = [env.loop(8) for _ in range(4)]
    env.load()
    check(env.cards() == [], "cards exist right after load")
    check(env.param("scan", "1") == 0, "scan failed")
    check(env.cards() == [], "PCI scan found cards in a VM")
    check(not any(is_claimed(d) for d in devs), "a device is claimed")


def t_test_mode_gate(env):
    """Test providers are refused without test_mode=1."""
    devs = [env.loop(8) for _ in range(2)]
    sh("insmod", env.module)
    rc = env.param("test_manual", " ".join(devs))
    check(rc == errno.EPERM, "test_manual without test_mode -> errno %d" % rc)
    check(env.cards() == [], "card created without test_mode")


def t_blank_set_claimed_no_disk(env):
    """Blank complete set: VALIDATED, claimed, no disk, nothing written."""
    devs = [env.loop(16) for _ in range(4)]
    before = [file_digest(env.backing(d)) for d in devs]
    env.load()
    card = env.assemble(devs)
    check(env.attr(card, "state") == "VALIDATED", env.attr(card, "state"))
    check(not os.path.exists("/sys/block/" + card), "disk exists for blank set")
    check(all(is_claimed(d) for d in devs), "members are not claimed")
    # device-mapper cannot take a claimed member either
    out = subprocess.run(["dmsetup", "create", "steal", "--noudevsync",
                          "--table", "0 8 linear %s 0" % devs[0]],
                         capture_output=True)
    check(out.returncode != 0, "dm could open a claimed member")
    # wrong or missing confirmation is refused
    check(env.set_attr(card, "initialize", "chunk_kib=128") == errno.EPERM,
          "initialize without confirm accepted")
    check(env.set_attr(card, "initialize", "confirm=yes") == errno.EPERM,
          "initialize with wrong confirm accepted")
    check(env.set_attr(card, "initialize", "confirm=ERASE chunk_kib=100")
          == errno.EINVAL, "non power-of-two chunk accepted")
    check(env.set_attr(card, "writable", "1") == errno.EINVAL,
          "writable accepted without a layout")
    env.release(card)
    check(not any(is_claimed(d) for d in devs), "members still claimed")
    sh("sync")
    after = [file_digest(env.backing(d)) for d in devs]
    check(before == after, "a blank member was modified")


def t_foreign_metadata_guard(env):
    """Foreign data where OpenRevo metadata goes needs the stronger word."""
    devs = [env.loop(12) for _ in range(4)]
    # something like an md v1.2 superblock: non-zero data at 4 KiB
    fd = os.open(devs[2], os.O_WRONLY)
    os.pwrite(fd, b"\xfc\x4e\x2b\xa9" + bytes(60) + b"old array", SB_PRIMARY)
    os.fsync(fd)
    os.close(fd)
    env.load()
    card = env.assemble(devs)
    check(env.attr(card, "state") == "VALIDATED", env.describe(card))
    check("foreign" in env.attr(card, "reason"), env.attr(card, "reason"))
    flags = [l.split()[6] for l in env.attr(card, "members").splitlines()]
    check(flags == ["-", "-", "foreign", "-"], "foreign flags %r" % flags)
    sh("sync")
    before = [file_digest(env.backing(d)) for d in devs]
    check(env.set_attr(card, "initialize", "confirm=ERASE") == errno.EPERM,
          "plain confirmation accepted over foreign metadata")
    sh("sync")
    check(before == [file_digest(env.backing(d)) for d in devs],
          "refused initialisation wrote to a member")
    check(env.set_attr(card, "initialize",
                       "confirm=ERASE-FOREIGN-METADATA") == 0, "init")
    check(env.attr(card, "state") == "READ_ONLY", env.describe(card))
    env.release(card)


def t_destroy_and_reinit(env):
    """Destroy needs read-only state and the UUID; members are blank after."""
    env.load()
    devs = [env.loop(12) for _ in range(4)]
    card = env.make_array(devs)
    uuid = env.attr(card, "array_uuid")
    check(env.param("destroy", "%s %s" % (card, uuid)) == errno.EINVAL,
          "destroy accepted on a writable array")
    check(env.set_attr(card, "writable", "0") == 0, "ro")
    check(env.param("destroy", card) == errno.EINVAL, "destroy without uuid")
    check(env.param("destroy", "%s %s" % (card, "0" * 8 + uuid[8:]))
          == errno.EPERM, "destroy with a wrong uuid")
    fd = os.open("/dev/" + card, os.O_RDONLY)
    check(env.param("destroy", "%s %s" % (card, uuid)) == errno.EBUSY,
          "destroy accepted while the disk is open")
    os.close(fd)
    check(env.attr(card, "state") == "READ_ONLY", env.describe(card))
    check(env.param("destroy", "%s %s" % (card, uuid)) == 0, "destroy")
    check(card not in env.cards(), "card still present after destroy")
    for d in devs:
        fd = os.open(d, os.O_RDONLY)
        for off in (SB_PRIMARY, SB_BACKUP):
            check(not any(os.pread(fd, SB_SIZE, off)), "metadata left on " + d)
        os.close(fd)
    card = env.assemble(devs)
    check(env.attr(card, "state") == "VALIDATED", env.describe(card))
    check("foreign" not in env.attr(card, "reason"), env.attr(card, "reason"))
    env.activate(card, chunk_kib=512, writable=False)
    check(env.attr(card, "chunk_sectors") == "1024", "chunk after re-init")
    check(env.attr(card, "array_uuid") != uuid, "uuid reused")
    env.release(card)


def t_read_only_rejects_writes(env):
    """READ_ONLY aggregate: every write fails, members stay untouched."""
    devs = [env.loop(16) for _ in range(4)]
    env.load()
    card = env.make_array(devs, writable=False)
    dev = "/dev/" + card
    sh("sync")
    before = [file_digest(env.backing(d)) for d in devs]

    for flags in (os.O_WRONLY, os.O_WRONLY | os.O_DIRECT):
        try:
            fd = os.open(dev, flags)
        except OSError as e:
            check(e.errno in (errno.EROFS, errno.EACCES, errno.EPERM),
                  "unexpected open error %d" % e.errno)
            continue
        try:
            pwrite_direct(fd, b"\xee" * 4096, 0)
            os.fsync(fd)
            raise Fail("write to read-only aggregate succeeded")
        except OSError:
            pass
        finally:
            os.close(fd)
    # discard is not offered at all
    check(read("/sys/block/%s/queue/discard_max_bytes" % card) == "0",
          "aggregate announces discard")
    check(read("/sys/block/%s/queue/write_zeroes_max_bytes" % card) == "0",
          "aggregate announces write zeroes")
    check(read("/sys/block/%s/ro" % card) == "1", "disk not marked read-only")
    data = read_all(dev)
    check(len(data) == int(env.attr(card, "array_sectors")) * SECTOR, "size")
    env.release(card)
    sh("sync")
    after = [file_digest(env.backing(d)) for d in devs]
    check(before == after, "member changed while aggregate was read-only")


def run_stripe_compare(env, nmembers, chunk_kib, size_mb, seed, sizes=None):
    rng = random.Random(seed)
    devs = [env.loop(s) for s in (sizes or [size_mb] * nmembers)]
    card = env.make_array(devs, chunk_kib=chunk_kib)
    dev = "/dev/" + card
    chunk = chunk_kib * 2
    sectors = int(env.attr(card, "array_sectors"))
    smallest = min(dev_size(d) for d in devs) // SECTOR
    expect = nmembers * ((smallest - DATA_OFFSET) // chunk * chunk)
    check(sectors == expect, "array_sectors %d, expected %d" % (sectors, expect))
    check(dev_size(dev) == sectors * SECTOR, "block device size")
    check(int(env.attr(card, "chunk_sectors")) == chunk, "chunk_sectors")
    check(read("/sys/block/%s/queue/minimum_io_size" % card) == str(chunk * 512),
          "io_min")
    check(read("/sys/block/%s/queue/optimal_io_size" % card)
          == str(chunk * 512 * nmembers), "io_opt")

    # write through OpenRevo, read back through OpenRevo
    image = read_all(dev)
    random_writes(dev, image, rng, 40)
    check(read_all(dev) == image, "read-back through OpenRevo differs")
    check(read_all(dev, direct=False) == image, "buffered read-back differs")

    # the same members through dm-striped must show the same bytes
    env.release(card)
    table = striped_table(devs, chunk, sectors)
    ref = env.dm_create("revo-ref", table)
    check(read_all(ref) == image, "dm-striped sees different data")

    # write through dm-striped, read through OpenRevo
    random_writes(ref, image, rng, 40)
    env.dm_remove("revo-ref")
    card = env.assemble(devs)
    check(env.attr(card, "state") == "READ_ONLY",
          "re-assembly gave %s" % env.attr(card, "state"))
    wait_for(lambda: os.path.exists("/dev/" + card), "disk")
    check(read_all("/dev/" + card) == image,
          "OpenRevo sees different data than dm-striped wrote")
    env.release(card)
    return devs


def t_stripe_vs_dm_reference(env):
    """4 members, 128 KiB chunks: byte-exact against dm-striped."""
    env.load()
    run_stripe_compare(env, 4, 128, 24, 1)


def t_stripe_vs_dm_matrix(env):
    """Other member counts and chunk sizes, byte-exact against dm-striped."""
    env.load()
    for n, chunk_kib in ((2, 4), (3, 64), (4, 512), (5, 16), (8, 256)):
        run_stripe_compare(env, n, chunk_kib, 12, 100 * n + chunk_kib)


def t_unequal_members(env):
    """Unequal capacities: every member limited to the smallest."""
    env.load()
    run_stripe_compare(env, 4, 128, 0, 7, sizes=[20, 12, 28, 16])


def t_split_fallback(env):
    """Without the chunk limit the defensive split path keeps data correct."""
    env.load(test_no_chunk_limit=1)
    rng = random.Random(3)
    devs = [env.loop(16) for _ in range(4)]
    card = env.make_array(devs, chunk_kib=16)
    dev = "/dev/" + card
    image = read_all(dev)
    random_writes(dev, image, rng, 40)
    check(read_all(dev) == image, "data differs with split fallback")
    check(env.stats(card)["split_fallback"] > 0, "fallback never ran")
    sectors = int(env.attr(card, "array_sectors"))
    env.release(card)
    ref = env.dm_create("revo-ref", striped_table(devs, 32, sectors))
    check(read_all(ref) == image, "dm-striped sees different data")
    env.dm_remove("revo-ref")


def t_no_fallback_with_limits(env):
    """With correct limits the block layer splits; the fallback stays idle."""
    env.load()
    rng = random.Random(4)
    devs = [env.loop(16) for _ in range(4)]
    card = env.make_array(devs, chunk_kib=16)
    image = read_all("/dev/" + card)
    random_writes("/dev/" + card, image, rng, 30)
    check(env.stats(card)["split_fallback"] == 0, "fallback ran")
    check(env.stats(card)["flush"] > 0, "no flush reached the driver")


def t_filesystem_persistence(env):
    """ext4 on the aggregate: journal flushes, data survives a module reload."""
    env.load()
    devs = [env.loop(32) for _ in range(4)]
    card = env.make_array(devs)
    dev = "/dev/" + card
    mnt = os.path.join(env.work, "mnt")
    os.makedirs(mnt, exist_ok=True)
    sh("mkfs.ext4", "-q", "-F", dev)
    sh("mount", dev, mnt)
    env.mounted = mnt
    rng = random.Random(5)
    digests = {}
    for i in range(12):
        data = rng.randbytes(rng.randrange(1, 3 << 20))
        with open(os.path.join(mnt, "f%d" % i), "wb") as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        digests["f%d" % i] = hashlib.sha256(data).hexdigest()
    stats = env.stats(card)
    check(stats["preflush_data"] > 0 or stats["flush"] > 0,
          "journal commits produced no flush: %r" % stats)
    # in use: neither release nor dropping write access is allowed
    env.release(card, expect_errno=errno.EBUSY)
    check(env.set_attr(card, "writable", "0") == errno.EBUSY,
          "write access dropped under a mounted file system")
    sh("umount", mnt)
    env.mounted = None

    # unload and reload: comes back read-only, never writable on its own
    env.unload()
    env.load()
    card = env.assemble(devs)
    check(env.attr(card, "state") == "READ_ONLY", env.attr(card, "state"))
    check(env.attr(card, "writable") == "0", "writable after reload")
    wait_for(lambda: os.path.exists("/dev/" + card), "disk")
    sh("mount", "-o", "ro,noload", "/dev/" + card, mnt)
    env.mounted = mnt
    for name, digest in digests.items():
        check(file_digest(os.path.join(mnt, name)) == digest,
              "file %s differs after reload" % name)
    sh("umount", mnt)
    env.mounted = None
    return stats


def t_metadata_damage(env):
    """Damaged, cloned, foreign and mixed metadata lock the aggregate."""
    env.load()
    a = [env.loop(12) for _ in range(4)]
    b = [env.loop(12) for _ in range(4)]
    ca = env.make_array(a, writable=False)
    cb = env.make_array(b, writable=False)
    check(env.attr(ca, "array_uuid") != env.attr(cb, "array_uuid"), "same uuid")
    env.release(ca)
    env.release(cb)

    def poke(dev, offset, data):
        fd = os.open(dev, os.O_WRONLY)
        os.pwrite(fd, data, offset)
        os.fsync(fd)
        os.close(fd)

    def peek(dev, offset, n=SB_SIZE):
        fd = os.open(dev, os.O_RDONLY)
        data = os.pread(fd, n, offset)
        os.close(fd)
        return data

    def state_of(devs):
        card = env.assemble(devs)
        st = (env.attr(card, "state"), env.attr(card, "reason"), card)
        return st

    # one copy damaged: still assembles (from the other copy)
    good = peek(a[1], SB_PRIMARY)
    poke(a[1], SB_PRIMARY + 100, b"\xff")
    st, reason, card = state_of(a)
    check(st == "READ_ONLY", "one damaged copy: %s (%s)" % (st, reason))
    check("bad-checksum" in env.attr(card, "members"), "damage not reported")
    env.release(card)

    # both copies of one member damaged: locked, not "blank"
    poke(a[1], SB_BACKUP + 100, b"\xff")
    st, reason, card = state_of(a)
    check(st == "LOCKED" and "metadata" in reason, "%s (%s)" % (st, reason))
    check(not os.path.exists("/sys/block/" + card), "disk for locked card")
    check(all(is_claimed(d) for d in a), "locked card released members")
    # the short confirmation is not enough for a card with OpenRevo metadata
    check(env.set_attr(card, "initialize", "confirm=ERASE") == errno.EPERM,
          "short confirm accepted for inconsistent metadata")
    env.release(card)
    poke(a[1], SB_PRIMARY, good)
    backup = bytearray(good)
    poke(a[1], SB_BACKUP + 100, b"\x00")

    # a member wiped completely inside an initialised set
    poke(a[1], SB_PRIMARY, bytes(SB_SIZE))
    poke(a[1], SB_BACKUP, bytes(SB_SIZE))
    st, reason, card = state_of(a)
    check(st == "LOCKED", "blank member in set: %s (%s)" % (st, reason))
    env.release(card)
    # restore member a[1] by re-initialising set a with the long confirmation
    card = env.assemble(a)
    check(env.set_attr(card, "initialize",
                       "confirm=ERASE-INCONSISTENT-METADATA") == 0,
          "re-initialise with the long confirmation failed")
    check(env.attr(card, "state") == "READ_ONLY", "not READ_ONLY")
    env.release(card)
    del backup

    # member of another array in the set
    st, reason, card = state_of([a[0], a[1], b[2], a[3]])
    check(st == "LOCKED" and "different arrays" in reason,
          "mixed arrays: %s (%s)" % (st, reason))
    env.release(card)

    # cloned member: identical identity twice
    for off in (SB_PRIMARY, SB_BACKUP):
        poke(a[3], off, peek(a[0], off))
    st, reason, card = state_of(a)
    check(st == "LOCKED" and "duplicate" in reason,
          "cloned member: %s (%s)" % (st, reason))
    env.release(card)

    # incomplete set: three of four
    st, reason, card = state_of(b[:3])
    check(st == "LOCKED" and "count" in reason,
          "three of four: %s (%s)" % (st, reason))
    env.release(card)

    # order of discovery does not matter, the metadata defines the order
    st, reason, card = state_of([b[2], b[0], b[3], b[1]])
    check(st == "READ_ONLY", "shuffled members: %s (%s)" % (st, reason))
    env.release(card)

    # a single device is never an array
    st, reason, card = state_of([b[0]])
    check(st == "LOCKED", "single member: %s" % st)
    check(env.set_attr(card, "initialize", "confirm=ERASE") == errno.EINVAL,
          "topology-locked card can be initialised")
    env.release(card)


def t_two_cards_scsi_topology(env):
    """Two simulated cards (SCSI hosts): members sorted to the right card."""
    hosts = env.scsi_debug_load(2, 4)
    env.load()
    cards = [env.assemble_host(h, 4) for h in hosts]
    check(cards[0] != cards[1], "one card for two hosts")
    for i, card in enumerate(cards):
        check(env.attr(card, "state") == "VALIDATED", env.describe(card))
        check(env.attr(card, "expected_members") == "4", "expected_members")
        members = env.attr(card, "members").splitlines()
        check(len(members) == 4, "member count")
        names = sorted(m.split()[2] for m in members)
        check(names == sorted(env.host_disks(hosts[i]).values()),
              "%s claimed %r" % (card, names))
        # port order follows the target id
        ports = [int(m.split()[1]) for m in members]
        check(ports == sorted(ports) and len(set(ports)) == 4, "port order")
    # the same host cannot become a second card
    check(env.assemble_host(hosts[0], 4) == cards[0], "card was replaced")
    check(sorted(env.cards()) == sorted(cards), "extra card appeared")

    # The four disks of a scsi_debug host share one store, i.e. they are
    # clones of each other. Initialising writes four identities and reads
    # back one: the duplicate must be detected and the card locked.
    rc = env.set_attr(cards[0], "initialize", "confirm=ERASE")
    check(rc != 0, "initialisation of cloned members succeeded")
    check(env.attr(cards[0], "state") == "LOCKED"
          and "duplicate" in env.attr(cards[0], "reason"),
          "cloned members: " + env.describe(cards[0]))
    check(not os.path.exists("/sys/block/" + cards[0]), "disk for clones")
    # the other card has its own store and is not affected
    check(env.attr(cards[1], "state") == "VALIDATED", env.describe(cards[1]))
    for card in cards:
        env.release(card)


def t_two_cards_data_isolation(env):
    """Two active arrays side by side never see each other's data."""
    env.load()
    sets = [[env.loop(12) for _ in range(4)] for _ in range(2)]
    cards = [env.make_array(devs, chunk_kib=32) for devs in sets]
    images = []
    for i, card in enumerate(cards):
        image = read_all("/dev/" + card)
        random_writes("/dev/" + card, image, random.Random(50 + i), 20)
        images.append(image)
    for i, card in enumerate(cards):
        check(read_all("/dev/" + card) == images[i], "%s: data differs" % card)
    check(images[0] != images[1], "both cards show the same data")
    for i, card in enumerate(cards):
        sectors = int(env.attr(card, "array_sectors"))
        env.release(card)
        ref = env.dm_create("revo-ref", striped_table(sets[i], 64, sectors))
        check(read_all(ref) == images[i], "dm-striped view of set %d" % i)
        env.dm_remove("revo-ref")


def t_missing_member(env):
    """A card with a missing member is locked and cannot be initialised."""
    (host,) = env.scsi_debug_load(1, 4)
    disks = env.host_disks(host)
    write("/sys/block/%s/device/delete" % disks[2], "1")
    wait_for(lambda: len(env.host_disks(host)) == 3, "member removal")
    env.load()
    card = env.assemble_host(host, 4)
    check(env.attr(card, "state") == "LOCKED", env.attr(card, "state"))
    check("3 of 4" in env.attr(card, "reason"), env.attr(card, "reason"))
    check(not os.path.exists("/sys/block/" + card), "disk for incomplete card")
    for word in ("ERASE", "ERASE-INCONSISTENT-METADATA"):
        check(env.set_attr(card, "initialize", "confirm=" + word)
              == errno.EINVAL, "incomplete card can be initialised")
    # the three present members are claimed nevertheless
    check(all(is_claimed("/dev/" + d) for d in env.host_disks(host).values()),
          "members of a locked card are free")
    # member comes back (rescan): assembling again gives a complete card
    write("/sys/class/scsi_host/host%d/scan" % host, "- - -")
    wait_for(lambda: len(env.host_disks(host)) == 4, "member rescan")
    card2 = env.assemble_host(host, 4)
    check(env.attr(card2, "state") == "VALIDATED",
          "after rescan: " + env.describe(card2))
    env.release(card2)


def t_member_removal_under_io(env):
    """A member vanishes during writes: errors, array gone, no hang."""
    disks = env.independent_scsi_disks(4)
    env.load()
    card = env.assemble(disks)
    dev = env.activate(card, chunk_kib=64)
    size = dev_size(dev)
    result = {}

    def writer():
        rng = random.Random(9)
        fd = os.open(dev, os.O_RDWR | os.O_DIRECT)
        try:
            end = time.monotonic() + 60
            while time.monotonic() < end:
                off = rng.randrange(0, size // (1 << 20)) << 20
                pwrite_direct(fd, rng.randbytes(1 << 20), off)
                os.fsync(fd)
            result["err"] = None
        except OSError as e:
            result["err"] = e.errno
        finally:
            os.close(fd)

    th = threading.Thread(target=writer)
    th.start()
    time.sleep(1.0)
    write("/sys/block/%s/device/delete" % os.path.basename(disks[1]), "1")
    th.join(90)
    check(not th.is_alive(), "writer hangs after member removal")
    check(result.get("err") is not None, "writes kept succeeding")
    wait_for(lambda: card not in env.cards(), "card removal")
    wait_for(lambda: not os.path.exists("/sys/block/" + card), "disk removal")
    # the surviving members are free again
    wait_for(lambda: not any(is_claimed(d) for d in disks
                             if os.path.exists(d) and d != disks[1]),
             "release of surviving members")


def t_member_removal_mounted(env):
    """A member vanishes under a mounted file system: clean failure."""
    disks = env.independent_scsi_disks(4)
    env.load()
    card = env.assemble(disks)
    dev = env.activate(card, chunk_kib=64)
    mnt = os.path.join(env.work, "mnt")
    os.makedirs(mnt, exist_ok=True)
    sh("mkfs.ext4", "-q", "-F", dev)
    sh("mount", dev, mnt)
    env.mounted = mnt
    with open(os.path.join(mnt, "a"), "wb") as f:
        f.write(os.urandom(2 << 20))
    write("/sys/block/%s/device/delete" % os.path.basename(disks[3]), "1")
    wait_for(lambda: card not in env.cards(), "card removal")
    failed = False
    try:
        with open(os.path.join(mnt, "b"), "wb") as f:
            f.write(os.urandom(4 << 20))
            f.flush()
            os.fsync(f.fileno())
    except OSError:
        failed = True
    check(failed, "fsync succeeded on a dead array")
    sh("umount", mnt)
    env.mounted = None
    # the dead disk was still open; the module must unload cleanly now
    env.unload()


def t_member_write_errors(env):
    """Write errors of one member reach the caller; nothing is retried here."""
    env.load()
    loops = [env.loop(16) for _ in range(4)]
    sectors = dev_size(loops[2]) // SECTOR
    linear = "0 %d linear %s 0" % (sectors, loops[2])
    flaky = env.dm_create("revo-flaky", linear)
    devs = [loops[0], loops[1], flaky, loops[3]]
    card = env.make_array(devs, chunk_kib=64)
    dev = "/dev/" + card
    image = read_all(dev)
    random_writes(dev, image, random.Random(11), 10)

    try:
        env.dm_reload("revo-flaky", "0 %d flakey %s 0 0 3600 1 error_writes"
                      % (sectors, loops[2]))
    except Fail:
        env.dm_reload("revo-flaky", "0 %d error" % sectors)

    # a 1 MiB write covers all four members; member 2 fails its part
    fd = os.open(dev, os.O_RDWR | os.O_DIRECT)
    try:
        pwrite_direct(fd, os.urandom(1 << 20), 0)
        raise Fail("write succeeded although a member failed")
    except OSError as e:
        check(e.errno == errno.EIO, "errno %d instead of EIO" % e.errno)
    finally:
        os.close(fd)
    # I/O errors alone do not kill the array (that is SCSI EH's decision)
    check(env.attr(card, "state") == "ACTIVE", env.attr(card, "state"))

    env.dm_reload("revo-flaky", linear)
    image[0:1 << 20] = read_all(dev)[0:1 << 20]     # that megabyte is undefined
    random_writes(dev, image, random.Random(12), 10)
    check(read_all(dev) == image, "data differs after error phase")
    env.release(card)
    env.dm_remove("revo-flaky")


def t_nowait_and_reads(env):
    """RWF_NOWAIT I/O either completes correctly or reports EAGAIN."""
    disks = env.independent_scsi_disks(4)
    env.load()
    card = env.assemble(disks)
    dev = env.activate(card, chunk_kib=64)
    # all members can do NOWAIT, so the aggregate must offer it
    check(read("/sys/block/%s/queue/nowait" % card) == "1"
          if os.path.exists("/sys/block/%s/queue/nowait" % card) else True,
          "aggregate does not offer NOWAIT")
    image = read_all(dev)
    random_writes(dev, image, random.Random(13), 10)
    # The block layer does not split NOWAIT bios (it answers EAGAIN), so
    # only requests inside one chunk can complete without blocking.
    chunk = 64 << 10
    fd = os.open(dev, os.O_RDWR | os.O_DIRECT)
    done = 0
    try:
        for i in range(64):
            length = (16 << 10) if i % 2 else (1 << 20)
            buf = mmap.mmap(-1, length)
            off = (i * 7 * chunk) % (len(image) - (1 << 20))
            try:
                n = os.preadv(fd, [buf], off, os.RWF_NOWAIT)
            except OSError as e:
                check(e.errno == errno.EAGAIN,
                      "RWF_NOWAIT read: errno %d" % e.errno)
                continue
            check(buf[:n] == image[off:off + n], "RWF_NOWAIT read: wrong data")
            if length <= chunk:
                done += 1
    finally:
        os.close(fd)
    check(done > 0, "no RWF_NOWAIT read completed")
    env.release(card)
    return "%d/32 in-chunk NOWAIT reads completed" % done


TESTS = [
    t_kunit_layout,
    t_load_is_inert,
    t_test_mode_gate,
    t_blank_set_claimed_no_disk,
    t_foreign_metadata_guard,
    t_destroy_and_reinit,
    t_read_only_rejects_writes,
    t_stripe_vs_dm_reference,
    t_stripe_vs_dm_matrix,
    t_unequal_members,
    t_split_fallback,
    t_no_fallback_with_limits,
    t_filesystem_persistence,
    t_metadata_damage,
    t_member_write_errors,
    t_two_cards_scsi_topology,
    t_two_cards_data_isolation,
    t_nowait_and_reads,
    t_missing_member,
    t_member_removal_under_io,
    t_member_removal_mounted,
]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--module", required=True, help="path to openrevo.ko")
    ap.add_argument("--modules-dir",
                    help="module tree for modprobe -d (scsi_debug)")
    ap.add_argument("--workdir", default="/tmp/openrevo-test")
    ap.add_argument("--only", action="append",
                    default=os.environ.get("REVO_ONLY", "").split(",")
                    if os.environ.get("REVO_ONLY") else None,
                    help="run only these tests (also: REVO_ONLY)")
    args = ap.parse_args()

    if os.geteuid() != 0:
        sys.exit("needs root (use ci/uml.sh to run without)")
    if os.path.isdir("/sys/module/openrevo"):
        sys.exit("openrevo is already loaded; refusing to interfere")

    env = Env(args)
    failed = 0
    print("TAP version 13")
    tests = [t for t in TESTS if not args.only or t.__name__ in args.only]
    for nr, test in enumerate(tests, 1):
        note, problems = "", []
        start = time.monotonic()
        try:
            note = test(env) or ""
        except Fail as e:
            problems.append(str(e))
        except Exception:
            problems.append(traceback.format_exc())
        problems += env.cleanup()
        env.take_log()
        log, env.pending_log = env.pending_log, []
        problems += ["kernel: " + l for l in log if BAD_KMSG.search(l)]
        ok = not problems
        failed += not ok
        print("%s %d %s # %.1fs%s" % ("ok" if ok else "not ok", nr,
                                       test.__name__, time.monotonic() - start,
                                       (" " + str(note)) if note else ""))
        for p in problems:
            for line in p.splitlines():
                print("    # " + line)
        if not ok:
            for line in log[-40:]:
                print("    | " + line)
        sys.stdout.flush()
    print("1..%d" % len(tests))
    print("# %d passed, %d failed" % (len(tests) - failed, failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
