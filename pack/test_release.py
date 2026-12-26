"""Offline checks. Only temporary game directories and the official local SDK ZIP are used."""
from pathlib import Path
from unittest.mock import patch
import tempfile
import unittest
import sys
from types import SimpleNamespace
import package
import runtime
import render_install as ri
import standalone_install as setup
import standalone_remove as uninstall
import standalone_setup as ui


class Release(unittest.TestCase):
    def test_bad_zip(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            bad = root / "bad.zip"
            bad.write_bytes(b"not a runtime")
            with patch.object(runtime, "urlopen", side_effect=AssertionError("unexpected network")):
                with self.assertRaises(ri.Blocked):
                    runtime.acquire(root / "candidate", bad, lambda msg: None)

    def test_install_and_remove(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp).resolve()
            steam = root / "steamapps"
            game = steam / "common/AbioticFactor"
            bin_dir = game / "AbioticFactor/Binaries/Win64"
            bin_dir.mkdir(parents=True)
            exe = bin_dir / ri.GAME_EXE
            exe.write_bytes(b"test only")
            (steam / setup.APP_MANIFEST).write_text(
                f'"appid" "{ri.APP}"\n"buildid" "{ri.BUILD}"\n"installdir" "{game.name}"\n"StateFlags" "4"\n')
            payload = root / "payload"
            payload.mkdir()
            inputs = package.inputs()
            hashes = package.hashes()
            for i, name in enumerate(sorted(inputs)):
                if name not in runtime.MEMBERS:
                    inputs[name].stage(payload / f"{i:02}.bin")
            catalog = SimpleNamespace(ALLOWED_ASI=(hashes[ri.PLUGIN],),
                                      EXPECTED={k:v for k,v in hashes.items() if k != ri.PLUGIN})
            local = root / "profile"
            messages = []
            with patch.dict(sys.modules, {"setup_payload": SimpleNamespace(HASHES=hashes),
                                          "remove_hashes": catalog}), \
                    patch.object(sys, "frozen", True, create=True), \
                    patch.object(sys, "_MEIPASS", str(root), create=True), \
                    patch.object(sys, "executable", str(package.VENDOR / "fixture.exe")), \
                    patch.object(runtime, "urlopen", side_effect=AssertionError("unexpected network")), \
                    patch.object(setup, "appdata", return_value=local), \
                    patch.object(ri, "GAME_HASH", ri.fingerprint(exe)), patch.object(ri, "ensure_closed"):
                def run(action, previous=None):
                    return ui.do_work(action, game, None, previous, messages.append)
                before = run("plan")
                self.assertEqual(before.pending, 18)
                self.assertFalse(messages)
                result = run("install", before.target)
                self.assertIn("100%", " ".join(messages))
                self.assertEqual(run("verify", result.target).title, "Files verified")
                plan = uninstall.review(roots=[game], local=local, executable=Path(sys.executable))
                self.assertEqual(len(plan.owned), 18)
                note = bin_dir / "scripts/keep.txt"
                note.write_text("user data")
                uninstall.remove(plan)
                self.assertEqual(note.read_text(), "user data")
                self.assertEqual(exe.read_bytes(), b"test only")
                self.assertFalse(plan.target.receipt.exists())
                self.assertFalse(any((bin_dir / name).exists() for name in ri.OWNED))


if __name__ == "__main__":
    unittest.main()
