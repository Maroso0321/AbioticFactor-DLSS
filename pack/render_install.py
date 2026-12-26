"""Manage the local Abiotic Factor client renderer. This tool never launches the game."""
from __future__ import annotations

import argparse
import csv
from dataclasses import dataclass
from hashlib import sha256
from io import StringIO
import json
import os
from pathlib import Path
import re
import shutil
import stat
import struct
import subprocess
import sys
import tempfile


PROJECT = Path(__file__).resolve().parents[1]
APP = "427410"
BUILD = "27221829"
GAME_EXE = "AbioticFactor-Win64-Shipping.exe"
GAME_HASH = "f42705a4e3e127a5e9e259dbb271b5323dcb940d39c7f067afa54bb1ef41f567"
LOADER_HASH = "badc560e509eb3dc416b9c0aa9d17541ab297fb38d2fdfae52d9699d8c8aed1b"
# Production Windows x64 files in NVIDIA Streamline v2.14.16. Development files are excluded.
NV_HASHES = {
    "nvngx_dlss.dll": "d00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e",
    "nvngx_dlssg.dll": "8d59d49b36410dd6b62fef2503a5871d347415bd85d943fa0848563a95dd50c7",
    "sl.common.dll": "38eea3b4209afc455636ea372b5933d65fcc13becec6c84d101dcfc4d8648f75",
    "sl.dlss.dll": "18871eea87c90345da97d8109faa81ea7d5840e8d99b51b55b0e46cfa177f84e",
    "sl.dlss_g.dll": "3ed9538df724993bea8a050195a6a78b9c8c8a566d5b05ade477aab3c390e90f",
    "sl.interposer.dll": "b1d7395aebd7b9722841d64dcf7433680020b6a8e421f851c16d5ba0c2182edf",
    "sl.pcl.dll": "5698c38e722318681f215c9fe68e45b9bedd51378acc699d8eee26e961e57770",
    "sl.reflex.dll": "443577e869352436ff7ec8f4d9c90418d3e95368436ce219261e0f4f07a38122",
}
LICENSES = {
    "nvngx_dlss.license.txt": "streamline/bin/x64/nvngx_dlss.license.txt",
    "reflex.license.txt": "streamline/bin/x64/reflex.license.txt",
    "streamline.license.txt": "streamline/license.txt",
    "streamline.3rd-party-licenses.md": "streamline/3rd-party-licenses.md",
    "ultimate-asi-loader.license.txt": "asi/license",
    "imgui.license.txt": "imgui/LICENSE.txt",
    "minhook.license.txt": "minhook/LICENSE.txt",
}
INI = (b"[GlobalSets]\r\nLoadFromScriptsOnly=1\r\nLoadRecursively=0\r\n"
       b"DontLoadFromDllMain=1\r\nDebugLog=0\r\n")
LOADER = "winmm.dll"
PLUGIN = "scripts/AbfRender.asi"
CONFIG = "scripts/global.ini"
NV = "AbfRender/nv/"
DIRECTORIES = ("scripts", "AbfRender", "AbfRender/nv")
OWNED = frozenset([PLUGIN, CONFIG, LOADER, *(NV+n for n in NV_HASHES), *(NV+n for n in LICENSES)])
OWNED_LOWER = frozenset(name.casefold() for name in OWNED)
STOCK = {"openimagedenoise.dll", "tbb.dll", "tbb12.dll", "tbbmalloc.dll",
         "d3d12/d3d12core.dll", "d3d12/d3d12sdklayers.dll"}


class Blocked(RuntimeError):
    """Validation failed. No existing file may be silently replaced."""


def check(condition, message):
    if not condition:
        raise Blocked(message)


def safe_stat(path: Path):
    """Reject junctions and symlinks, including dangling links."""
    try:
        info = path.lstat()
    except FileNotFoundError:
        return None
    check(not stat.S_ISLNK(info.st_mode) and
          not getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT,
          f"Unexpected redirected path: {path}")
    return info


def fingerprint(path: Path):
    info = safe_stat(path)
    if info is None:
        return None
    check(stat.S_ISREG(info.st_mode), f"Expected a regular file: {path}")
    h = sha256()
    with path.open("rb") as source:
        for block in iter(lambda: source.read(1024*1024), b""):
            h.update(block)
    return h.hexdigest()


def ensure_closed():
    check(os.name == "nt", "Changing the installation requires Windows")
    command = Path(os.environ["SystemRoot"]) / "System32/tasklist.exe"
    listing = subprocess.check_output([str(command), "/fo", "csv", "/nh"], timeout=20,
                                      creationflags=subprocess.CREATE_NO_WINDOW)
    names = [row[0].casefold() for row in csv.reader(StringIO(listing.decode("mbcs", "replace")))
             if len(row) >= 2 and row[1].isdigit()]
    check(names, "Unable to check for running game processes")
    check(not any(name.startswith("abioticfactor") for name in names),
          "Close Abiotic Factor and any test copies before modifying files")


def validate_release(path: Path):
    # Keep removal usable after deleting the build environment.
    try:
        import pefile
    except ImportError as exc:
        raise Blocked("Missing pefile. Install requirements.txt first") from exc
    check(safe_stat(path) and path.is_file(), f"Missing release build: {path}")
    data = path.read_bytes()
    try:
        with pefile.PE(data=data, fast_load=True) as image:
            check(image.FILE_HEADER.Machine == 0x8664 and image.is_dll() and
                  image.OPTIONAL_HEADER.Magic == 0x20B, "Expected a Windows x64 DLL")
            image.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY["IMAGE_DIRECTORY_ENTRY_EXPORT"]])
            exports = getattr(image, "DIRECTORY_ENTRY_EXPORT", None)
            names = {s.name for s in exports.symbols if s.address and not s.forwarder} if exports else set()
            check({b"InitializeASI", b"AbfRenderReleaseBuild"} <= names, "Missing release exports")
    except (pefile.PEFormatError, struct.error) as exc:
        raise Blocked("Invalid release file") from exc
    check(f"ABF_RENDER_RELEASE_{BUILD}\0".encode() in data, "Missing release identifier or unsupported build")
    return sha256(data).hexdigest()


@dataclass(frozen=True)
class File:
    source: Path | bytes
    digest: str

    def stage(self, target):
        if isinstance(self.source, bytes):
            target.write_bytes(self.source)
        else:
            shutil.copyfile(self.source, target)
        check(fingerprint(target) == self.digest, f"Source changed during staging: {target.name}")


def payload():
    raise Blocked("Use the packaged setup.")


def check_build(root, folder):
    manifest = root.parent.parent / f"appmanifest_{APP}.acf"
    check(root.parent.name.casefold() == "common" and manifest.is_file(), "Steam app manifest missing")
    fields = dict(re.findall(r'^\s*"(appid|buildid|installdir|StateFlags)"\s+"([^"]+)"',
                             manifest.read_text(encoding="utf-8-sig"), re.M))
    check(fields.get("appid") == APP and fields.get("buildid") == BUILD and
          fields.get("installdir", "").casefold() == root.name.casefold(),
          f"Expected Steam AppID {APP}, build {BUILD}")
    check(fields.get("StateFlags") == "4", "Steam installation is not idle")
    check(fingerprint(folder / GAME_EXE) == GAME_HASH, "Game executable SHA-256 mismatch")


def game_folder(root):
    folder = root
    for part in ("AbioticFactor", "Binaries", "Win64"):
        folder /= part
        info = safe_stat(folder)
        check(info and stat.S_ISDIR(info.st_mode), f"Missing game directory: {folder}")
    for name in DIRECTORIES:
        path = folder / name
        info = safe_stat(path)
        check(info is None or stat.S_ISDIR(info.st_mode), f"Expected directory: {path}")
    return folder


def conflicts(folder):
    """Inspect only this title's Win64 directory. Never traverse a link to another installation."""
    pending = [folder]
    while pending:
        for f in pending.pop().iterdir():
            mode = safe_stat(f)
            check(mode is not None, f"Directory changed while checking: {f}")
            rel = f.relative_to(folder).as_posix()
            lower = rel.casefold()
            if stat.S_ISDIR(mode.st_mode):
                check(lower not in ("ue4ss", "mods", "ue4ss_mods"), f"Other mod loader found: {rel}")
                pending.append(f)
                continue
            if lower in OWNED_LOWER or lower in STOCK:
                continue
            if (f.suffix.lower() in (".dll", ".asi", ".cxx", ".addon", ".addon64") or
                    f.name.casefold() in ("global.ini", "winmm.ini", "abfrender.ini", "ue4ss-settings.ini") or
                    lower.startswith(("abfrender/nv/", "scripts/", "plugins/", "update/"))):
                raise Blocked(f"Conflicting loader, plugin or configuration: {rel}")


def receipt_path(root):
    key = sha256(str(root).casefold().encode("utf8")).hexdigest()[:24]
    return PROJECT / "local/render-install" / (key + ".json")


def receipt_for(root, files, dirs):
    return {"format": 1, "game": str(root), "build": BUILD, "exe_sha256": GAME_HASH,
            "files": files, "created_dirs": sorted(dirs)}


def read_receipt(path, root):
    if not safe_stat(path):
        return receipt_for(root, {}, [])
    state = json.loads(path.read_text(encoding="utf8"))
    check(isinstance(state, dict), "Unexpected receipt")
    files, dirs = state.get("files"), state.get("created_dirs")
    check(isinstance(files, dict) and isinstance(dirs, list) and set(files) == OWNED
          and all(d in DIRECTORIES for d in dirs)
          and all(isinstance(h, str) and re.fullmatch("[0-9a-f]{64}", h) for h in files.values())
          and state == receipt_for(root, files, dirs), "Receipt does not match this installation")
    return state


def commit(path, state):
    if state is None:
        path.unlink()
        return
    path.parent.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=path.parent) as td:
        record = Path(td) / "install.json"
        record.write_text(json.dumps(state, ensure_ascii=False, indent=2)+"\n", encoding="utf8")
        record.replace(path)


def check_owned(folder, previous, remove):
    found = {}
    for name in OWNED:
        actual = fingerprint(folder / name)
        if actual:
            if name not in previous and remove:
                continue
            check(name in previous, f"Untracked file exists: {name}")
            check(actual == previous[name], f"Manually changed file, preserved: {name}")
            found[name] = actual
    return found


def deploy(folder, receipt, state, before, plan, remove):
    """Stage a complete set, detach the loader first, activate it last and restore on exceptions."""
    expected = {k:v.digest for k,v in plan.items()}
    changed = [name for name in plan if before.get(name) != expected[name]]
    if remove and not state["files"]:
        return "No local installation receipt. No files changed."
    ensure_closed()
    if not remove and not changed:
        return "Already installed and verified"
    if remove:
        changed = sorted(before)
    if LOADER in changed:
        changed.remove(LOADER)
    changed.append(LOADER)
    stage = Path(tempfile.mkdtemp(prefix="abf-render-", dir=folder.parent))
    new, old, inserted, created = {}, {}, [], []
    keep = False
    try:
        if not remove:
            for i, name in enumerate(changed):
                new[name] = stage / f"new-{i}"
                plan[name].stage(new[name])
        root = Path(state["game"])
        game_folder(root)
        if not remove:
            check_build(root, folder)
            conflicts(folder)
        if check_owned(folder, state["files"], remove) != before:
            raise Blocked("Installation changed during staging")
        ensure_closed()
        for i, name in enumerate(reversed(changed)):
            if name in before:
                backup = stage / f"old-{i}-{Path(name).name}.bak"
                (folder / name).rename(backup)
                old[name] = backup
        if not remove:
            for rel in DIRECTORIES:
                d = folder / rel
                if not safe_stat(d):
                    d.mkdir()
                    created.append(rel)
            for name in changed:
                if name == LOADER:
                    ensure_closed()
                target = folder / name
                check(safe_stat(target) is None, f"Target appeared while installing: {name}")
                new[name].rename(target)
                inserted.append(name)
            for name, h in expected.items():
                check(fingerprint(folder/name) == h, f"Final verification failed: {name}")
        tracked_dirs = set(state["created_dirs"]) | set(created)
        commit(receipt, None if remove else receipt_for(Path(state["game"]), expected, tracked_dirs))
    except BaseException:
        try:
            for name in reversed(inserted):
                path = folder / name
                check(fingerprint(path) == expected[name], f"Changed during rollback: {name}")
                path.rename(new[name])
            for name in reversed(old):
                old[name].rename(folder / name)
            for name in reversed(created):
                (folder / name).rmdir()
        except BaseException as error:
            keep = True
            raise Blocked(f"Rollback interrupted. Backups preserved at {stage}: {error}") from error
        raise
    finally:
        if not keep:
            for file in (*new.values(), *old.values()):
                file.unlink(missing_ok=True)
            stage.rmdir()
    if remove:
        for name in reversed(DIRECTORIES):
            if name in state["created_dirs"]:
                try:
                    (folder / name).rmdir()  # Empty directories created by this installer only.
                except OSError:
                    pass
        return f"Removed {len(before)} recorded files. Other files and user settings were preserved."
    return f"Verified {len(expected)} files, wrote {len(changed)}. Receipt: {receipt}"


def manage(action, game, *, receipt_override=None, package=None):
    """The standalone UI supplies its own verified package and persistent receipt location."""
    check(action in ("plan", "install", "verify", "status", "remove"), "Unrecognized action")
    root = Path(game).resolve(strict=True)
    folder = game_folder(root)
    receipt = receipt_path(root) if receipt_override is None else Path(receipt_override)
    state = read_receipt(receipt, root)
    remove = action == "remove"
    if not remove:
        check_build(root, folder)
        conflicts(folder)
    current = check_owned(folder, state["files"], remove)
    if action == "status":
        check(state["files"] and current == state["files"], "Not installed or incomplete")
        return f"Verified {len(current)} files against the local receipt"
    plan = {} if remove else (payload if package is None else package)()
    if not remove:
        check(set(plan) == OWNED, "Unexpected renderer file list")
    pending = [name for name, item in plan.items() if current.get(name) != item.digest]
    if action == "plan":
        ensure_closed()
        return f"Ready for {len(plan)} files. {len(pending)} changed inputs. No files written."
    if action == "verify":
        check(not pending, "Not installed or release differs: " + ", ".join(pending))
        return f"Verified {len(plan)} release files and Steam build {BUILD}"
    return deploy(folder, receipt, state, current, plan, remove)
