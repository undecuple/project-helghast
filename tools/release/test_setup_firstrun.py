#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Host tests for the portable setup window's public firstrun.py contract."""

import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parent))
import firstrun as fr  # noqa: E402


class SetupFirstRunTest(unittest.TestCase):
    def setUp(self):
        self.root = Path(self.enterContext(tempfile.TemporaryDirectory(prefix="kz3-setup-host-")))
        self.log_dir = self.root / "helghast-setup"
        self.ini = self.root / "kz3-install.ini"
        self.output = io.StringIO()

    def run_first(self, *args, log_dir=None, log_name="first-run.log"):
        arguments = [
            "--root", str(self.root), "--dump", str(self.root / "disc"),
            "--jobs", "1", "--spu-fma", "off", "--low-memory", "off",
            "--log-dir", str(self.log_dir if log_dir is None else log_dir),
            "--log-name", log_name, *args,
        ]
        return fr.main(arguments, steps=[], out=self.output, ask=self.unexpected_prompt)

    def unexpected_prompt(self, question):
        self.fail(f"Noninteractive first run prompted: {question}")

    def test_strict_log_writes_inside_the_requested_directory(self):
        self.assertEqual(self.run_first("--strict-log-dir"), 0)
        destination = self.log_dir / "first-run.log"
        self.assertTrue(destination.is_file())
        self.assertIn(f"LOG path={destination}", self.output.getvalue().splitlines())

    def test_strict_log_rejects_unwritable_location_without_fallback(self):
        blocked = self.root / "file-not-directory"
        blocked.write_text("unchanged", encoding="utf-8")
        stderr = io.StringIO()
        with patch.object(fr, "pick_log", side_effect=AssertionError("attempted temporary log fallback")):
            with contextlib.redirect_stderr(stderr), self.assertRaises(SystemExit) as result:
                self.run_first("--strict-log-dir", log_dir=blocked)
        self.assertEqual(result.exception.code, 2)
        self.assertIn("--strict-log-dir requires a writable --log-dir", stderr.getvalue())
        self.assertEqual(blocked.read_text(encoding="utf-8"), "unchanged")

    def test_strict_log_rejects_a_filename_that_leaves_the_directory(self):
        stderr = io.StringIO()
        with contextlib.redirect_stderr(stderr), self.assertRaises(SystemExit) as result:
            self.run_first("--strict-log-dir", log_name="../outside.log")
        self.assertEqual(result.exception.code, 2)
        self.assertIn("--strict-log-dir requires a plain filename", stderr.getvalue())
        self.assertFalse((self.root / "outside.log").exists())

    def test_portable_noninteractive_sets_mode_and_preserves_other_settings(self):
        self.ini.write_text("[install]\nportable=0\n[online]\ncheck_updates=1\n", encoding="utf-8")
        self.assertEqual(self.run_first("--strict-log-dir", "--portable"), 0)
        settings = fr.ini_parser(self.ini)
        self.assertEqual(settings.get("install", "portable"), "1")
        self.assertEqual(settings.get("online", "check_updates"), "1")

    def test_portable_noninteractive_without_flag_preserves_existing_mode(self):
        self.ini.write_text("[install]\nportable=0\n[online]\ncheck_updates=1\n", encoding="utf-8")
        before = self.ini.read_bytes()
        self.assertEqual(self.run_first("--strict-log-dir"), 0)
        self.assertEqual(self.ini.read_bytes(), before)

    def test_strict_portable_dry_run_does_not_create_ini_or_log(self):
        self.assertEqual(self.run_first("--strict-log-dir", "--portable", "--dry-run"), 0)
        self.assertFalse(self.ini.exists())
        self.assertFalse(self.log_dir.exists())

    def test_progress_line_has_the_fields_used_by_setup(self):
        steps = [fr.Step("check", "Check", 1, None), fr.Step("compile", "Compile", 2, None)]
        with patch.object(fr.time, "monotonic", side_effect=[100.0, 103.0]):
            runner = fr.Runner(None, steps, None, out=self.output)
            runner.progress(1, 1, 2)
        self.assertEqual(
            self.output.getvalue().splitlines(),
            ["PROGRESS step=2/2 name=compile done=1 total=2 elapsed=3 pct=66.7"],
        )


if __name__ == "__main__":
    unittest.main()
