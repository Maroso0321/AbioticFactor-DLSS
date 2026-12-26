"""Windows Steam discovery and read-only setup review. No game or Steam process is launched."""
from __future__ import annotations

import ctypes
import os
from dataclasses import dataclass
from hashlib import sha256
from pathlib import Path
import re
import subprocess
import sys

import render_install as ri


ERRORS = (ri.Blocked, OSError, ValueError, subprocess.SubprocessError)
APP_MANIFEST = f"appmanifest_{ri.APP}.acf"
COUNT = len(ri.OWNED)


def _local_path(path):
    """A drive-letter path only. Do not follow UNC locations reported by a VDF file."""
    return path.is_absolute() and (os.name != "nt" or bool(re.fullmatch(r"[a-zA-Z]:", path.drive)))


def steam_locations():
    import winreg

    keys = [
        (winreg.HKEY_CURRENT_USER, "SteamPath", 0),
        (winreg.HKEY_LOCAL_MACHINE, "InstallPath", winreg.KEY_WOW64_32KEY),
        (winreg.HKEY_LOCAL_MACHINE, "InstallPath", winreg.KEY_WOW64_64KEY),
    ]
    for hive, value_name, view in keys:
        try:
            with winreg.OpenKey(hive, r"Software\Valve\Steam", 0, winreg.KEY_READ | view) as key:
                value, kind = winreg.QueryValueEx(key, value_name)
            if kind in (winreg.REG_SZ, winreg.REG_EXPAND_SZ):
                yield Path(os.path.expandvars(value))
        except OSError:
            continue
    for name in ("ProgramFiles(x86)", "ProgramFiles"):
        if os.environ.get(name):
            yield Path(os.environ[name]) / "Steam"
    # Fixed disks only. Look at the two conventional locations, never a recursive drive scan.
    drives = ctypes.windll.kernel32.GetLogicalDrives()
    for i in range(26):
        root = f"{chr(65 + i)}:\\"
        if (drives & (1 << i)) and ctypes.windll.kernel32.GetDriveTypeW(root) == 3:
            yield Path(root) / "SteamLibrary"
            yield Path(root) / "Steam"


def library_paths(contents):
    # Modern nested VDF: "path" "...". Older Steam clients use "1" "...".
    for key, raw in re.findall(r'^\s*"(path|\d+)"\s+"([^"\r\n]+)"', contents, re.I | re.M):
        if key.isdigit() and raw.isdigit():  # app size records under "apps"
            continue
        path = Path(raw.replace("\\\\", "\\"))
        if _local_path(path) and ".." not in path.parts:
            yield path


def steam_info(steamapps):
    path = steamapps / APP_MANIFEST
    ri.check(ri.safe_stat(path) and path.is_file(), f"Missing Steam manifest in {steamapps}")
    values = dict(re.findall(r'^\s*"(appid|installdir|StateFlags)"\s+"([^"\r\n]+)"',
                             path.read_text(encoding="utf-8-sig"), re.M))
    name = values.get("installdir", "")
    ri.check(values.get("appid") == ri.APP and name and name == name.rstrip(". ")
             and not re.search(r'[\\/:*?"<>|\x00-\x1f]', name), "Invalid Steam installation record.")
    return name, values.get("StateFlags")


def discover(locations=None):
    """Return distinct candidates. A duplicate library entry does not select a second game."""
    locations = steam_locations() if locations is None else locations
    libraries = {}
    for base in dict.fromkeys(locations):
        if not _local_path(base):
            continue
        libraries[base] = None
        for rel in ("steamapps/libraryfolders.vdf", "config/libraryfolders.vdf"):
            try:
                vdf = base / rel
                libraries.update(dict.fromkeys(library_paths(vdf.read_text(encoding="utf-8-sig"))))
            except (OSError, ValueError):
                continue
    found = {}
    for base in libraries:
        steamapps = base / "steamapps"
        try:
            name, _ = steam_info(steamapps)
            root = steamapps / "common" / name
            if root.is_dir():
                found[root] = None
        except ERRORS:
            continue
    return tuple(found)


def verified_payload(folder, hashes):
    """Flat inert payload names keep all game DLLs out of the installer's DLL search path."""
    ri.check(isinstance(hashes, dict) and set(hashes) == ri.OWNED, "Invalid embedded file list.")
    ri.check(ri.safe_stat(folder) and folder.is_dir(), "Missing embedded files.")
    fixed = {ri.NV + name: value for name, value in ri.NV_HASHES.items()}
    fixed.update({ri.LOADER: ri.LOADER_HASH, ri.CONFIG: sha256(ri.INI).hexdigest()})
    plan = {}
    for i, name in enumerate(sorted(ri.OWNED)):
        path = folder / f"{i:02}.bin"
        actual = ri.validate_release(path) if name == ri.PLUGIN else ri.fingerprint(path)
        ri.check(actual and actual == hashes[name] and actual == fixed.get(name, actual),
                 f"Embedded file failed verification: {name}")
        plan[name] = ri.File(path, actual)
    return plan


def bundled_payload():
    if not getattr(sys, "frozen", False):
        return ri.payload()
    from setup_payload import HASHES
    from runtime import preview
    return preview(Path(sys._MEIPASS) / "payload", HASHES)


def appdata():
    home = Path(os.environ.get("LOCALAPPDATA", ""))
    ri.check(_local_path(home), "Windows local application data is unavailable.")
    return home


@dataclass(frozen=True)
class Target:
    root: Path
    receipt: Path
    digest: str | None
    legacy: bool

    def refresh(self):
        ri.safe_stat(self.receipt.parent.parent)
        ri.safe_stat(self.receipt.parent)
        ri.check(ri.fingerprint(self.receipt) == self.digest,
                 "The installation record changed. Check again before continuing.")
        _validate_root(self.root)


def _validate_root(path):
    ri.check(_local_path(path) and path.parent.name.casefold() == "common"
             and path.parent.parent.name.casefold() == "steamapps",
             r"Select the game folder inside steamapps\common.")
    for directory in (path.parent.parent, path.parent, path):
        ri.check(ri.safe_stat(directory) and directory.is_dir(), f"Missing directory: {directory}")
    name, flags = steam_info(path.parent.parent)
    ri.check(name.casefold() == path.name.casefold(), "The folder does not match Steam's game record.")
    ri.check(flags == "4", "Wait for Steam to finish downloading or updating the game.")


def target_for(game, *, local, executable, manual=None):
    _validate_root(game)
    root = game.resolve(strict=True)
    filename = ri.receipt_path(root).name
    primary = local / "AbfRender/Install" / filename
    legacy = []
    # Never compile the developer's project location or personal record into the EXE.
    base = executable.parent
    if base.parent.name.casefold() == "build":
        base = base.parent.parent
    elif base.name.casefold() in ("build", "tools"):
        base = base.parent
    legacy.append(base / "local/render-install" / filename)
    if manual:
        ri.check(_local_path(manual) and manual.name.casefold() == filename.casefold()
                 and manual.parent.name.casefold() == "render-install",
                 f"Choose {filename} from the previous local\\render-install folder.")
        ri.check(ri.safe_stat(manual), "The selected installation record is missing.")
        legacy.append(manual)
    records = []
    for path in dict.fromkeys([primary, *legacy]):
        ri.safe_stat(path.parent.parent)
        ri.safe_stat(path.parent)
        if ri.safe_stat(path):
            records.append(path)
    ri.check(len(records) <= 1, "Multiple installation records found. Keep one verified record and check again.")
    record = records[0] if records else primary
    digest = ri.fingerprint(record)
    state = ri.read_receipt(record, root)
    if digest:
        ri.check(state["files"].get(ri.LOADER) == ri.LOADER_HASH and
                 state["files"].get(ri.CONFIG) == sha256(ri.INI).hexdigest(),
                 "The record belongs to another loader or configuration.")
        ri.check(record.resolve() == record.absolute(), "Redirected installation record.")
    ri.check(not record.is_relative_to(root), "An installation record cannot be stored inside the game.")
    return Target(root, record, digest, record != primary)


def run_action(target, action, package=bundled_payload):
    target.refresh()
    return ri.manage(action, target.root, receipt_override=target.receipt, package=package)


@dataclass(frozen=True)
class Review:
    target: Target | None
    title: str
    detail: str
    pending: int = 0
    removable: bool = False
    blocked: bool = False


def review(target, package=bundled_payload):
    removable = False
    try:
        if target.digest:
            # Removal stays available after a game update, but never for modified files.
            target.refresh()
            state = ri.read_receipt(target.receipt, target.root)
            ri.check_owned(ri.game_folder(target.root), state["files"], True)
            removable = True
        result = run_action(target, "plan", package)
        match = re.fullmatch(r"Ready for (\d+) files\. (\d+) changed inputs\. No files written\.", result)
        ri.check(match and int(match[1]) == COUNT and 0 <= int(match[2]) <= COUNT, "Unexpected preflight result.")
        count = int(match[2])
        if not count:
            return Review(target, "Up to date", f"All {COUNT} files match this release. Open Settings > Graphics in game.", 0, removable)
        if target.digest:
            return Review(target, "Update or repair available",
                          f"{count} of {COUNT} files need to be updated or restored. Your settings will be kept.",
                          count, removable)
        return Review(target, "Ready to install",
                      f"Steam build {ri.BUILD} verified. Installation adds {COUNT} files.", count)
    except ERRORS as exc:
        if removable:
            try:
                ri.ensure_closed()
            except ERRORS as process_error:
                return Review(target, "Setup paused", str(process_error), blocked=True)
        return Review(target, "Setup paused", str(exc), removable=removable, blocked=True)
