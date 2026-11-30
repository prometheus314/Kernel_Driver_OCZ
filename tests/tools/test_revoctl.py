#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# Copyright (C) 2026 Melowsyne Unipessoal Lda
"""
Tests for the autostart part of tools/revoctl (autostart, up, down) against a
fake sysfs tree: no module, no root. The fake does not react to writes, so
the tests check what revoctl wrote and where.
"""

import contextlib
import importlib.machinery
import importlib.util
import io
import os
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "..", "tools", "revoctl")

loader = importlib.machinery.SourceFileLoader("revoctl", TOOL)
spec = importlib.util.spec_from_loader("revoctl", loader)
ctl = importlib.util.module_from_spec(spec)
loader.exec_module(ctl)

U1 = "0f1e2d3c-4b5a-4697-8877-665544332211"
U2 = "11111111-2222-3333-4444-555555555555"


class Fake(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        r = self.tmp.name
        ctl.CLASS = os.path.join(r, "class") + "/"
        ctl.PARAMS = os.path.join(r, "params") + "/"
        ctl.DEV = os.path.join(r, "dev") + "/"
        ctl.CONF = os.path.join(r, "etc", "arrays.conf")
        for d in (ctl.CLASS, ctl.PARAMS, ctl.DEV):
            os.makedirs(d)
        for p in ("scan", "release"):
            open(ctl.PARAMS + p, "w").close()

    def tearDown(self):
        self.tmp.cleanup()

    def card(self, name, state, uuid="", reason=""):
        d = os.path.join(ctl.CLASS, name)
        os.makedirs(d)
        for k, v in (("state", state), ("array_uuid", uuid),
                     ("reason", reason), ("writable", "")):
            with open(os.path.join(d, k), "w") as f:
                f.write(v + "\n" if v else "")
        if state in ("READ_ONLY", "ACTIVE"):
            open(ctl.DEV + name, "w").close()

    def read(self, path):
        with open(path) as f:
            return f.read()

    def run_ctl(self, *argv):
        """Returns (exit code, stdout, stderr)."""
        out, err = io.StringIO(), io.StringIO()
        code = 0
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            try:
                ctl.main(list(argv))
            except SystemExit as e:
                code = e.code if isinstance(e.code, int) else 1
                if not isinstance(e.code, int) and e.code:
                    err.write(str(e.code))
        return code, out.getvalue(), err.getvalue()

    def test_autostart_writes_and_removes(self):
        self.card("revo0", "READ_ONLY", U1)
        self.assertEqual(self.run_ctl("autostart", "revo0", "rw")[0], 0)
        self.assertEqual(ctl.conf_read(), {U1: "rw"})
        self.run_ctl("autostart", "revo0", "ro")
        self.assertEqual(ctl.conf_read(), {U1: "ro"})
        self.run_ctl("autostart", "revo0", "off")
        self.assertEqual(ctl.conf_read(), {})

    def test_autostart_needs_an_array(self):
        self.card("revo0", "VALIDATED")
        code, _, err = self.run_ctl("autostart", "revo0", "rw")
        self.assertNotEqual(code, 0)
        self.assertIn("no array", err)
        self.assertFalse(os.path.exists(ctl.CONF))

    def test_up_without_configuration_does_nothing(self):
        self.card("revo0", "READ_ONLY", U1)
        code, out, _ = self.run_ctl("up", "--timeout", "0")
        self.assertEqual(code, 0)
        self.assertIn("nothing to do", out)
        self.assertEqual(self.read(ctl.PARAMS + "scan"), "")
        self.assertEqual(self.read(ctl.CLASS + "revo0/writable"), "")

    def test_up_sets_only_configured_arrays_writable(self):
        self.card("revo0", "READ_ONLY", U1)
        self.card("revo1", "READ_ONLY", U2)
        ctl.conf_write({U2: "rw"})
        code, out, _ = self.run_ctl("up", "--timeout", "0")
        self.assertEqual(code, 0)
        self.assertEqual(self.read(ctl.PARAMS + "scan"), "1")
        self.assertEqual(self.read(ctl.CLASS + "revo1/writable"), "1")
        self.assertEqual(self.read(ctl.CLASS + "revo0/writable"), "")
        self.assertNotIn("revo0", out)

    def test_up_ro_entry_stays_read_only(self):
        self.card("revo0", "READ_ONLY", U1)
        ctl.conf_write({U1: "ro"})
        self.assertEqual(self.run_ctl("up", "--timeout", "0")[0], 0)
        self.assertEqual(self.read(ctl.CLASS + "revo0/writable"), "")

    def test_up_fails_when_array_is_missing(self):
        self.card("revo0", "LOCKED", reason="3 of 4 members found")
        ctl.conf_write({U1: "rw"})
        code, _, err = self.run_ctl("up", "--timeout", "0")
        self.assertEqual(code, 1)
        self.assertIn(U1, err)
        self.assertIn("3 of 4 members", err)
        self.assertEqual(self.read(ctl.CLASS + "revo0/writable"), "")

    def test_up_never_initialises(self):
        self.card("revo0", "VALIDATED")
        open(ctl.CLASS + "revo0/initialize", "w").close()
        ctl.conf_write({U1: "rw"})
        self.run_ctl("up", "--timeout", "0")
        self.assertEqual(self.read(ctl.CLASS + "revo0/initialize"), "")

    def test_bad_configuration_is_rejected(self):
        os.makedirs(os.path.dirname(ctl.CONF))
        with open(ctl.CONF, "w") as f:
            f.write(U1 + " readwrite\n")
        code, _, err = self.run_ctl("up", "--timeout", "0")
        self.assertNotEqual(code, 0)
        self.assertIn("line 1", err)
        self.assertEqual(self.read(ctl.PARAMS + "scan"), "")

    def test_down_makes_read_only_then_releases(self):
        self.card("revo0", "ACTIVE", U1)
        code, out, _ = self.run_ctl("down")
        self.assertEqual(code, 0)
        self.assertEqual(self.read(ctl.CLASS + "revo0/writable"), "0")
        self.assertEqual(self.read(ctl.PARAMS + "release"), "revo0")
        self.assertIn("released", out)

    def test_down_without_module_is_quiet(self):
        ctl.PARAMS = os.path.join(self.tmp.name, "absent") + "/"
        self.assertEqual(self.run_ctl("down"), (0, "", ""))


if __name__ == "__main__":
    unittest.main()
