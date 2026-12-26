"""Build one Windows installer from the exact validated local release."""
from __future__ import annotations

import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

import render_install as ri
import standalone_install as setup


NAME = "AbfRender-Setup"
BUILD = ri.PROJECT / "build"
DEST = BUILD / "standalone" / f"{NAME}.exe"
def icon():
    """Small two-chevron application mark, generated locally without external artwork."""
    images = []
    for size in (16, 24, 32, 48, 64, 128):
        pixels = bytearray()
        for y in reversed(range(size)):
            for x in range(size):
                dx, dy = abs((x + .5) / size - .5), (y + .5) / size
                color = (30, 25, 8, 255)
                if max(dx, abs(dy - .5)) > .375 and (
                        (max(dx - .375, 0) ** 2 + max(abs(dy - .5) - .375, 0) ** 2) > .125 ** 2):
                    color = (0, 0, 0, 0)
                elif dx < .36:
                    height = dy - dx * .58
                    if .15 <= height <= .33:
                        color = (202, 241, 106, 255)
                    elif .42 <= height <= .60:
                        color = (145, 158, 49, 255)
                pixels.extend(color)
        mask = bytes(((size + 31) // 32) * 4 * size)
        header = struct.pack("<IIIHHIIIIII", 40, size, 2 * size, 1, 32, 0, len(pixels), 0, 0, 0, 0)
        images.append((size, header + pixels + mask))
    directory = bytearray(struct.pack("<HHH", 0, 1, len(images)))
    offset = 6 + 16 * len(images)
    for size, data in images:
        directory.extend(struct.pack("<BBBBHHII", size, size, 0, 0, 1, 32, len(data), offset))
        offset += len(data)
    return bytes(directory) + b"".join(data for _, data in images)


def smoke_test(exe, scratch):
    # No venv, project tools, Steam install, GPU, desktop interaction or personal directories.
    env = {k: os.environ[k] for k in ("SYSTEMROOT", "WINDIR", "COMSPEC") if k in os.environ}
    env.update(TMP=str(scratch), TEMP=str(scratch), LOCALAPPDATA=str(scratch / "app"),
               APPDATA=str(scratch / "roaming"), USERPROFILE=str(scratch / "user"),
               PATH=str(Path(env["SYSTEMROOT"]) / "System32"))
    subprocess.run([str(exe), "--self-test"], check=True, timeout=90, cwd=exe.parent, env=env,
                   creationflags=subprocess.CREATE_NO_WINDOW)


def verify_cycle(work, files):
    """Exercise the real release files under a fresh synthetic Steam root. Never bundled."""
    from unittest.mock import patch

    scratch = work / "mock"
    steam = scratch / "steamapps"
    game = steam / "common/AbioticFactor"
    folder = game / "AbioticFactor/Binaries/Win64"
    folder.mkdir(parents=True)
    marker = b"test data only - never execute"
    (folder / ri.GAME_EXE).write_bytes(marker)
    (steam / setup.APP_MANIFEST).write_text(
        f'"appid" "{ri.APP}"\n"buildid" "{ri.BUILD}"\n"installdir" "{game.name}"\n"StateFlags" "4"\n',
        encoding="utf8")
    ri.check(game.resolve().is_relative_to(work.resolve()) and setup.discover([scratch]) == (game,),
             "Mock installation root unavailable")
    destination = DEST
    options = dict(local=scratch / "profile", executable=scratch / "downloads" / destination.name)

    def package():
        return files

    def inventory():
        return {path.relative_to(game): ri.fingerprint(path) if path.is_file() else None
                for path in game.rglob("*")}

    before = inventory()
    with patch.object(ri, "GAME_HASH", sha256(marker).hexdigest()), patch.object(ri, "ensure_closed"):
        fresh = setup.target_for(game, **options)
        first = package
        ri.check(setup.review(fresh, first).pending == 18 and inventory() == before, "Unsafe plan")
        setup.run_action(fresh, "install", first)
        installed = setup.target_for(game, **options)
        setup.run_action(installed, "verify", package)
        setup.run_action(installed, "remove", package)
        ri.check(not installed.receipt.exists() and inventory() == before, "Mock removal failed")
