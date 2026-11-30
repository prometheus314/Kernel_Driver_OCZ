#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (C) 2026 Melowsyne Unipessoal Lda
"""
Tests for tools/revo-inventory against synthetic sysfs trees: no hardware,
no root. Run with: python3 -m unittest discover -s tests/tools
"""

import importlib.machinery
import importlib.util
import io
import os
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "..", "tools", "revo-inventory")

loader = importlib.machinery.SourceFileLoader("revo_inventory", TOOL)
spec = importlib.util.spec_from_loader("revo_inventory", loader)
inv = importlib.util.module_from_spec(spec)
loader.exec_module(inv)

REF_SECTORS = 234441648     # what the members of the reference card report
X2_NAME = "RevoDrive 3 X2 PCIe SSD 240 GB (Marvell SAS Controller)"


class FakeSysfs:
    """Builds the part of sysfs the tool reads."""

    def __init__(self, root):
        self.sys = os.path.join(root, "sys")
        self.proc = os.path.join(root, "proc")
        os.makedirs(os.path.join(self.sys, "bus", "pci", "devices"))
        os.makedirs(self.proc)
        self.mounts = []
        self.next_sd = 0

    def put(self, path, data):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        mode = "wb" if isinstance(data, bytes) else "w"
        with open(path, mode) as f:
            f.write(data)

    def add_card(self, address, host, device=0x1041, vendor=0x1b85):
        card = os.path.join(self.sys, "devices", "pci0000:00", address)
        for name, value in (("vendor", "0x%04x" % vendor),
                            ("device", "0x%04x" % device),
                            ("subsystem_vendor", "0x1b85"),
                            ("subsystem_device", "0x%04x" % device),
                            ("revision", "0x02"),
                            ("current_link_speed", "5.0 GT/s PCIe"),
                            ("current_link_width", "4"),
                            ("max_link_width", "8"),
                            ("reset_method", "pm bus")):
            self.put(os.path.join(card, name), value + "\n")
        os.symlink(card, os.path.join(self.sys, "bus", "pci", "devices",
                                      address))
        return (card, host)

    def add_member(self, card, phy, target, serial, wwn, sectors=REF_SECTORS,
                   lun=0, name=None):
        card_dir, host = card
        name = name or "sd" + "abcdefghijklmnop"[self.next_sd]
        self.next_sd += 1
        end = "end_device-%d:%d" % (host, target)
        hctl = "%d:0:%d:%d" % (host, target, lun)
        base = os.path.join(card_dir, "host%d" % host, "port-%d:%d" % (host,
                            target), end)
        self.put(os.path.join(base, "sas_device", end, "phy_identifier"),
                 "%d\n" % phy)
        sdev = os.path.join(base, "target%d:0:%d" % (host, target), hctl)
        self.put(os.path.join(sdev, "model"), "OCZ-REVODRIVE3 X\n")
        self.put(os.path.join(sdev, "rev"), "2.25\n")
        if wwn:
            self.put(os.path.join(sdev, "wwid"), wwn + "\n")
        if serial:
            raw = serial.encode()
            self.put(os.path.join(sdev, "vpd_pg80"),
                     bytes([0, 0x80, 0, len(raw)]) + raw)
        blk = os.path.join(sdev, "block", name)
        self.put(os.path.join(blk, "size"), "%d\n" % sectors)
        self.put(os.path.join(blk, "ro"), "0\n")
        self.put(os.path.join(blk, "queue", "logical_block_size"), "512\n")
        self.put(os.path.join(blk, "queue", "physical_block_size"), "512\n")
        os.makedirs(os.path.join(blk, "holders"))
        os.symlink("../..", os.path.join(blk, "device"))
        return blk

    def add_partition(self, blk, nr):
        name = os.path.basename(blk) + str(nr)
        self.put(os.path.join(blk, name, "partition"), "%d\n" % nr)
        return name

    def mount(self, devname):
        self.mounts.append("/dev/%s /mnt ext4 rw 0 0\n" % devname)
        self.put(os.path.join(self.proc, "mounts"), "".join(self.mounts))

    def full_card(self, address, host, serial_prefix):
        card = self.add_card(address, host)
        for i, phy in enumerate((0, 1, 4, 5)):
            self.add_member(card, phy, i, "%s-%d" % (serial_prefix, i),
                            "naa.5e83a97%s%d" % (serial_prefix, i))
        return card


class InventoryTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.fs = FakeSysfs(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def run_inventory(self, names=None):
        return inv.inventory(self.fs.sys, self.fs.proc, pci_names=names or {})

    def test_reference_card(self):
        self.fs.full_card("0000:06:00.0", 6, "A")
        (card,) = self.run_inventory()
        self.assertTrue(card["usable"], card["problems"])
        self.assertEqual(card["pci_id"], "1b85:1041")
        self.assertEqual(card["expected_members"], 4)
        self.assertEqual([m["port"] for m in card["members"]], [0, 1, 4, 5])
        self.assertEqual([m["port_kind"] for m in card["members"]],
                         ["phy"] * 4)
        self.assertEqual([m["serial"] for m in card["members"]],
                         ["A-0", "A-1", "A-2", "A-3"])

    def test_no_card(self):
        self.assertEqual(self.run_inventory(), [])
        self.assertEqual(inv.main(["--sysfs-root", self.fs.sys,
                                   "--proc-root", self.fs.proc, "--json"]), 2)

    def test_other_vendors_are_ignored(self):
        card = self.fs.add_card("0000:09:00.0", 9, device=0xa808,
                                vendor=0x144d)
        self.fs.add_member(card, 0, 0, "S", "eui.1", name="sdz")
        self.assertEqual(self.run_inventory(), [])

    def test_two_cards_are_kept_apart(self):
        self.fs.full_card("0000:06:00.0", 6, "A")
        self.fs.full_card("0000:07:00.0", 7, "B")
        cards = self.run_inventory()
        self.assertEqual([c["address"] for c in cards],
                         ["0000:06:00.0", "0000:07:00.0"])
        for card, prefix in zip(cards, "AB"):
            self.assertTrue(card["usable"], card["problems"])
            self.assertEqual(len(card["members"]), 4)
            for m in card["members"]:
                self.assertTrue(m["serial"].startswith(prefix))
        names = [m["name"] for c in cards for m in c["members"]]
        self.assertEqual(len(set(names)), 8)

    def test_member_order_ignores_device_names(self):
        """sdX names follow discovery order; the port decides."""
        card = self.fs.add_card("0000:06:00.0", 6)
        for name, phy, target in (("sdd", 0, 0), ("sdc", 1, 1),
                                  ("sdb", 4, 2), ("sda", 5, 3)):
            self.fs.add_member(card, phy, target, "S" + name, "W" + name,
                               name=name)
        (card,) = self.run_inventory()
        self.assertEqual([m["name"] for m in card["members"]],
                         ["sdd", "sdc", "sdb", "sda"])

    def test_missing_member(self):
        card = self.fs.add_card("0000:06:00.0", 6)
        for i, phy in enumerate((0, 1, 5)):
            self.fs.add_member(card, phy, i, "S%d" % i, "W%d" % i)
        (card,) = self.run_inventory()
        self.assertFalse(card["usable"])
        self.assertIn("3 of 4 members found", card["problems"])

    def test_no_members(self):
        self.fs.add_card("0000:06:00.0", 6)
        (card,) = self.run_inventory()
        self.assertFalse(card["usable"])
        self.assertIn("0 of 4 members found", card["problems"])

    def test_extra_member(self):
        card = self.fs.full_card("0000:06:00.0", 6, "A")
        self.fs.add_member(card, 6, 4, "A-9", "naa.9")
        (card,) = self.run_inventory()
        self.assertIn("5 of 4 members found", card["problems"])

    def test_duplicate_identity(self):
        card = self.fs.add_card("0000:06:00.0", 6)
        for i, phy in enumerate((0, 1, 4, 5)):
            self.fs.add_member(card, phy, i, "SAME" if i < 2 else "S%d" % i,
                               "W%d" % i)
        (card,) = self.run_inventory()
        self.assertFalse(card["usable"])
        self.assertIn("duplicate serial number", card["problems"])

    def test_duplicate_port(self):
        card = self.fs.add_card("0000:06:00.0", 6)
        for i, phy in enumerate((0, 1, 4, 4)):
            self.fs.add_member(card, phy, i, "S%d" % i, "W%d" % i)
        (card,) = self.run_inventory()
        self.assertIn("two members on the same port", card["problems"])

    def test_missing_identity_is_reported(self):
        card = self.fs.add_card("0000:06:00.0", 6)
        for i, phy in enumerate((0, 1, 4, 5)):
            self.fs.add_member(card, phy, i, None if i == 2 else "S%d" % i,
                               "W%d" % i)
        (card,) = self.run_inventory()
        self.assertIn("member without serial number", card["notes"])

    def test_unconfirmed_model(self):
        card = self.fs.add_card("0000:06:00.0", 6, device=0x1021)
        for i in range(2):
            self.fs.add_member(card, i, i, "S%d" % i, "W%d" % i)
        (card,) = self.run_inventory()
        self.assertFalse(card["usable"])
        self.assertIsNone(card["expected_members"])
        self.assertTrue(any("not a confirmed model" in p
                            for p in card["problems"]))

    def test_capacity_contradiction(self):
        """PCI name says 240 GB, four members report 120 GB each."""
        self.fs.full_card("0000:06:00.0", 6, "A")
        (card,) = self.run_inventory({"0000:06:00.0": X2_NAME})
        self.assertEqual(card["reported_bytes"], 4 * REF_SECTORS * 512)
        self.assertTrue(any("capacity contradiction" in n
                            for n in card["notes"]), card["notes"])
        # the contradiction is a note: capacity comes from the members
        self.assertTrue(card["usable"])

    def test_capacity_consistent_name(self):
        self.fs.full_card("0000:06:00.0", 6, "A")
        (card,) = self.run_inventory({"0000:06:00.0":
                                      "RevoDrive 3 X2 PCIe SSD 480 GB"})
        self.assertFalse(any("contradiction" in n for n in card["notes"]))

    def test_unequal_sizes(self):
        card = self.fs.add_card("0000:06:00.0", 6)
        for i, phy in enumerate((0, 1, 4, 5)):
            self.fs.add_member(card, phy, i, "S%d" % i, "W%d" % i,
                               sectors=REF_SECTORS - 1000 * i)
        (card,) = self.run_inventory()
        self.assertTrue(card["usable"])
        self.assertTrue(any("smallest" in n for n in card["notes"]))

    def test_mounted_member_blocks(self):
        card = self.fs.add_card("0000:06:00.0", 6)
        blks = [self.fs.add_member(card, phy, i, "S%d" % i, "W%d" % i)
                for i, phy in enumerate((0, 1, 4, 5))]
        part = self.fs.add_partition(blks[1], 1)
        self.fs.mount(part)
        (card,) = self.run_inventory()
        self.assertFalse(card["usable"])
        self.assertIn("sdb is mounted", card["problems"])
        self.assertIn("sdb has a partition table", card["notes"])

    def test_redaction_keeps_identities_distinct(self):
        self.fs.full_card("0000:06:00.0", 6, "A")
        cards = self.run_inventory()
        inv.redact(cards)
        serials = [m["serial"] for m in cards[0]["members"]]
        self.assertEqual(len(set(serials)), 4)
        self.assertTrue(all(s.startswith("redacted-") for s in serials))
        self.assertFalse(any("A-" in s for s in serials))

    def test_text_output(self):
        self.fs.full_card("0000:06:00.0", 6, "A")
        out = io.StringIO()
        inv.print_text(self.run_inventory({"0000:06:00.0": X2_NAME}), out)
        text = out.getvalue()
        self.assertIn("members: 4 found, 4 expected", text)
        self.assertIn("topology complete and unambiguous", text)


if __name__ == "__main__":
    unittest.main()
