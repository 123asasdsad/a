#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Copyright (c) 2026, OPPO Pad Mini (OPD2515) Native macOS Port contributors. All rights reserved.
"""Host tests of opd-sleepd: which panel-offs it puts the tablet to sleep after."""
from __future__ import annotations

import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
HARNESS = ROOT / "tests/opd_sleepd_harness.c"


@unittest.skipUnless(sys.platform == "darwin" and shutil.which("clang"), "needs clang and the macOS SDK")
class SleepAfterPanelOffTests(unittest.TestCase):
    exe: Path

    @classmethod
    def setUpClass(cls) -> None:
        cls.tmp = tempfile.TemporaryDirectory()
        cls.exe = Path(cls.tmp.name) / "opd_sleepd_harness"
        subprocess.run(["clang", "-O1", "-Wall", "-Werror", "-fsanitize=address,undefined", str(HARNESS), "-o", str(cls.exe),
                        "-framework", "IOKit", "-framework", "CoreFoundation"], check=True, capture_output=True)

    @classmethod
    def tearDownClass(cls) -> None:
        cls.tmp.cleanup()

    def sleeps(self, script: str, mac_sleep: str = "1") -> int:
        out = subprocess.run([str(self.exe), script, mac_sleep], check=True, capture_output=True, text=True).stdout
        return int(out.strip().splitlines()[-1].removeprefix("sleeps="))

    def test_power_key_and_cover_sleep_after_the_grace(self) -> None:
        self.assertEqual(self.sleeps("LO"), 1)

    def test_macos_display_sleep_is_left_to_macos(self) -> None:
        self.assertEqual(self.sleeps("LM"), 0)
        self.assertEqual(self.sleeps("LMLO"), 1)  # the power key after macOS's display sleep

    def test_a_kernel_that_cannot_tell_keeps_the_old_behaviour(self) -> None:
        self.assertEqual(self.sleeps("LN"), 1)

    def test_off_for_macos_published_after_the_change(self) -> None:
        self.assertEqual(self.sleeps("LD"), 0)

    def test_cover_closed_on_a_panel_off_for_macos(self) -> None:
        self.assertEqual(self.sleeps("LMC"), 1)

    def test_macos_system_sleep_never_sleeps_as_after_the_power_key(self) -> None:
        self.assertEqual(self.sleeps("LM", "0"), 1)   # pmset sleep 0: macOS would stay awake with the panel off
        self.assertEqual(self.sleeps("LD", "0"), 1)
        self.assertEqual(self.sleeps("LM", "10"), 0)

    def test_unreadable_macos_settings_sleep_as_after_the_power_key(self) -> None:
        self.assertEqual(self.sleeps("LM", "-"), 1)


if __name__ == "__main__":
    unittest.main()
