"""Fast tests for installer cancellation and destination safeguards."""
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from threading import Event, Thread
import unittest
from unittest.mock import patch

import ut_dos_installer as installer


class InstallerTest(unittest.TestCase):
    def setUp(self):
        scratch = TemporaryDirectory(dir=installer.HERE, prefix=".installer-unit.")
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        self.game = self.root / "Undertale"
        self.game.mkdir()
        (self.game / "game.unx").touch()
        self.dest = self.root / "DOS game"
        self.dest.mkdir()
        self.log = []

    def test_installation_cannot_write_into_game(self):
        with self.assertRaisesRegex(ValueError, "outside"):
            installer.prepare(self.game, self.game / "DOS game")

    def test_both_launchers_share_the_same_data_and_keep_saves(self):
        save = self.dest / "FILE0"
        save.write_bytes(b"existing save")
        (self.dest / "PLAY4.BAT").write_bytes(b"older launcher")
        plan = installer.prepare(self.game, self.dest)
        self.assertIn("PLAY4.BAT", plan.existing)

        def fake_conversion(work):
            for name in installer.EXPECTED:
                (work / name).write_bytes(b"fixture")
            return 0

        instance = installer.Installation(plan, self.log.append)
        with patch.object(instance, "convert", side_effect=fake_conversion):
            self.assertEqual(instance.run(), 0, self.log)
        for name in ("PLAY.BAT", "PLAY4.BAT", "UNDERTAL.EXE", "UTNOFPU.EXE",
                     "UT4FPU.EXE", "UT4NOFPU.EXE", "HOW-TO-PLAY.TXT"):
            self.assertEqual((self.dest / name).read_bytes(), (installer.HERE.parent / name).read_bytes())
        self.assertEqual(set(installer.EXPECTED), {p.name for p in self.dest.glob("*.DAT")})
        self.assertEqual(save.read_bytes(), b"existing save")

    def test_symlink_in_destination_requires_different_folder(self):
        (self.dest / "GAME.DAT").symlink_to(self.game / "game.unx")
        with self.assertRaisesRegex(ValueError, "safely replace"):
            installer.prepare(self.game, self.dest)

    def test_changes_after_approval_stop_before_conversion(self):
        plan = installer.prepare(self.game, self.dest)
        path = self.dest / "GAME.DAT"
        path.write_bytes(b"created after approval")
        instance = installer.Installation(plan, self.log.append)
        with patch.object(instance, "convert") as convert:
            self.assertEqual(instance.run(), 2)
            convert.assert_not_called()
        self.assertEqual(path.read_bytes(), b"created after approval")
        self.assertFalse((self.dest / installer.WORK_NAME).exists())

    def test_hash_mismatch_leaves_existing_files_intact(self):
        game_dat = self.dest / "GAME.DAT"
        game_dat.write_bytes(b"original data")
        plan = installer.prepare(self.game, self.dest)
        instance = installer.Installation(plan, self.log.append)
        with patch.object(instance, "convert", return_value=1):
            self.assertEqual(instance.run(), 1)
        self.assertEqual(game_dat.read_bytes(), b"original data")
        self.assertFalse((self.dest / "UNDERTAL.EXE").exists())
        self.assertFalse((self.dest / installer.WORK_NAME).exists())

    def test_active_worker_cancellation_cleans_staging(self):
        ready = Event()
        result = []
        save = self.dest / "FILE0"
        save.write_bytes(b"my game save")

        def log(line):
            self.log.append(line)
            if line == "Ready to cancel":
                ready.set()

        instance = installer.Installation(installer.prepare(self.game, self.dest), log)
        child = r"""
import subprocess, sys, time
if sys.stdin.readline() == "start\n":
    subprocess.Popen([sys.executable, "-B", "-c", "import time; time.sleep(40)"])
    print("Ready to cancel", flush=True)
    time.sleep(40)
"""
        # The grandchild inherits stdout. Reading to EOF completes promptly
        # only when cancellation stops the full conversion process tree.
        with patch.object(installer, "worker_command", return_value=[sys.executable, "-B", "-c", child]):
            thread = Thread(target=lambda: result.append(instance.run()))
            thread.start()
            try:
                self.assertTrue(ready.wait(10), self.log)
            finally:
                instance.cancel()
                thread.join(5)
        self.assertFalse(thread.is_alive(), self.log)
        self.assertEqual(result, [130])
        self.assertEqual(list(self.dest.iterdir()), [save])
        self.assertEqual(save.read_bytes(), b"my game save")


if __name__ == "__main__":
    unittest.main()
