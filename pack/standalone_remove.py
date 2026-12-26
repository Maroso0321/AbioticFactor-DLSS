"""One-purpose AbfRender remover. Never infer ownership from a DLL name."""
from __future__ import annotations

import ctypes
from dataclasses import dataclass
from hashlib import sha256
import os
from pathlib import Path
import re
import stat
import sys
import uuid

import render_install as ri
import standalone_install as setup

PROFILE_NAMES = ("Settings.ini", f"Render-{ri.BUILD}.log", "Render-previous.log")
STAGE_PREFIX = ".abf-remove-"


def catalog():
    from remove_hashes import ALLOWED_ASI, EXPECTED
    return frozenset(ALLOWED_ASI), dict(EXPECTED)


def approved():
    allowed, expected = catalog()
    ri.check(len(ri.OWNED) == 18 and set(expected) == ri.OWNED - {ri.PLUGIN},
             "The removal file list is incomplete.")
    ri.check(allowed and all(re.fullmatch("[0-9a-f]{64}", v) for v in (*allowed, *expected.values())),
             "Invalid removal checksums.")
    fixed = {ri.LOADER: ri.LOADER_HASH, ri.CONFIG: sha256(ri.INI).hexdigest()}
    fixed.update({ri.NV + name: h for name, h in ri.NV_HASHES.items()})
    ri.check(all(expected[name] == h for name, h in fixed.items()), "Unrecognized renderer version.")
    return allowed, expected


def verify_path(path):
    info = ri.safe_stat(path)
    ri.check(info and stat.S_ISREG(info.st_mode) and info.st_nlink == 1 and
             path.resolve(strict=True) == path.absolute() and
             not getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_READONLY,
             f"Linked, missing or read-only file. Kept {path.name}.")
    return info


def loader_in_use(folder):
    # Only check possible co-users of the loader. Notes and other user files
    # never become deletion candidates, even inside a directory we created.
    for d in (folder, folder / "scripts", folder / "plugins", folder / "AbfRender/nv"):
        if not ri.safe_stat(d):
            continue
        ri.check(d.is_dir(), f"Unexpected directory layout at {d.name}.")
        for f in d.iterdir():
            if f.relative_to(folder).as_posix().casefold() in ri.OWNED_LOWER:
                continue
            name = f.name.casefold()
            if (f.suffix.lower() in (".asi", ".addon", ".addon64") or
                    name in ("winmm.ini", "winmm.asi", "global.ini", "ue4ss", "ue4ss-settings.ini") or
                    (d != folder and f.suffix.lower() in (".dll", ".cxx"))):
                raise ri.Blocked(f"Another plugin may share the loader. Kept all files. Found {f.name}.")


def generated(name, raw):
    if name == "Settings.ini":
        # Only the unedited five-key format written by savePreferences().
        # Preserve comments, extra keys, other sections and user-created presets.
        return bool(re.fullmatch(
            rb"\[Graphics\]\r?\nMode=[0-5]\r?\nReflex=[0-2]\r?\nMultiplier=[1-6]\r?\n"
            rb"DynamicMFG=[01]\r?\nFPSLimit=(?:[0-9]{1,3}|1000)(?:\r?\n)?", raw))
    if name not in PROFILE_NAMES[1:]:
        return False
    lines = raw.splitlines()
    return bool(lines and re.fullmatch(rb"\d+ supported game build", lines[0]) and
                re.search(rb"(?m)^\d+ graphics instrumentation ready\r?$", raw) and
                re.search(rb"(?m)^\d+ renderer device [\da-fA-F]+:[\da-fA-F]+ matched ", raw) and
                all(re.fullmatch(rb"\d+ [^\0\r\n]+", line) for line in lines))


def profile_files(local, target):
    profile = local / "AbfRender"
    if not ri.safe_stat(profile):
        return (), ()
    ri.check(profile.resolve() == profile.absolute(), "Redirected AbfRender profile.")
    records = {profile / "Install", target.receipt.parent}
    shared = any(p != target.receipt for d in records if ri.safe_stat(d) for p in d.glob("*.json"))
    found, kept = [], []
    for name in PROFILE_NAMES:
        p = profile / name
        info = ri.safe_stat(p)
        if not info:
            continue
        if (shared or not stat.S_ISREG(info.st_mode) or info.st_nlink != 1 or
                info.st_size > (512 if name == "Settings.ini" else 8 * 1024 * 1024) or
                getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_READONLY):
            kept.append(name)
            continue
        data = p.read_bytes()
        if generated(name, data):
            found.append((p, sha256(data).hexdigest()))
        else:
            kept.append(name)
    return tuple(found), tuple(kept)


@dataclass(frozen=True)
class Plan:
    target: setup.Target
    local: Path
    executable: Path
    folder: Path
    owned: tuple
    profile: tuple
    kept: tuple
    created: tuple

    @property
    def items(self):
        # Detach the ASI loader first. Keep the record for any failed retries.
        return self.owned + self.profile + ((self.target.receipt, self.target.digest),)


def review(*, roots, local, executable):
    """Read-only review. Never auto-select among multiple Steam copies."""
    roots = tuple(dict.fromkeys(roots))
    ri.check(len(roots) == 1, "No unique Abiotic Factor installation was found in Steam.")
    root = roots[0]
    ri.check(root.absolute() == root.resolve(strict=True), "Redirected Steam game folder.")
    target = setup.target_for(root, local=local, executable=executable)
    folder = ri.game_folder(target.root)
    ri.check(ri.safe_stat(folder / ri.GAME_EXE) and (folder / ri.GAME_EXE).is_file(),
             "The Steam game executable is missing.")
    profile = local / "AbfRender"
    for parent in {folder, folder / "scripts", folder / "AbfRender/nv", target.receipt.parent, profile}:
        if ri.safe_stat(parent):
            ri.check(not any(parent.glob(STAGE_PREFIX + "*.bak")),
                     f"An unfinished removal backup was found in {parent}. Keep it for recovery.")
    ri.check(not any(folder.parent.glob("abf-render-*")), "An installer backup needs attention.")
    if not target.digest:
        ri.check(not any(ri.safe_stat(folder / n) for n in (ri.PLUGIN, ri.NV + "sl.interposer.dll")),
                 "No installation record. Use the removal tool that came with your version.")
        return None
    verify_path(target.receipt)
    state = ri.read_receipt(target.receipt, target.root)
    allowed, expected = approved()
    plugin = state["files"].get(ri.PLUGIN)
    ri.check(plugin in allowed and state["files"] == {**expected, ri.PLUGIN: plugin},
             "This installation record is for a different release. Use its matching uninstaller.")
    ri.check(len(set(state["created_dirs"])) == len(state["created_dirs"]), "Invalid folder record.")
    ri.ensure_closed()
    loader_in_use(folder)
    found = ri.check_owned(folder, state["files"], True)
    order = (ri.LOADER, *sorted(ri.OWNED - {ri.LOADER}))
    owned = tuple((folder / name, found[name]) for name in order if name in found)
    for path, digest in owned:
        verify_path(path)
        if path == folder / ri.PLUGIN:
            ri.check(ri.validate_release(path) == digest, "Unrecognized AbfRender plugin.")
    extra, kept = profile_files(local, target)
    target.refresh()
    return Plan(target, local, executable, folder, owned, extra, kept, tuple(state["created_dirs"]))


def _same(path, digest):
    verify_path(path)
    ri.check(ri.fingerprint(path) == digest, f"File changed during removal. Kept {path.name}.")


def remove(plan):
    ri.check(os.name == "nt" and isinstance(plan, Plan), "A checked Windows installation is required.")
    current = review(roots=(plan.target.root,), local=plan.local, executable=plan.executable)
    ri.check(current == plan, "The installation changed. Run the uninstaller again.")
    # Use same-volume renames on Windows. A locked file or a new conflict before
    # the commit will restore each earlier file without replacing any other file.
    nonce = uuid.uuid4().hex
    moved = []
    try:
        ri.ensure_closed()
        plan.target.refresh()
        loader_in_use(plan.folder)
        for index, (path, digest) in enumerate(plan.items):
            _same(path, digest)
            backup = path.with_name(f"{STAGE_PREFIX}{nonce}-{index}.bak")
            path.rename(backup)
            moved.append((path, backup, digest))
        ri.ensure_closed()
        setup._validate_root(plan.target.root)
        ri.game_folder(plan.target.root)
        loader_in_use(plan.folder)
        ri.check(not any(ri.safe_stat(plan.folder / n) for n in ri.OWNED),
                 "Another program wrote a renderer file during removal.")
        for path, backup, digest in moved:
            ri.check(not ri.safe_stat(path), f"A file reappeared at {path}.")
            _same(backup, digest)
        # All files were staged successfully. Delete only the checked backups,
        # with the receipt last so an interrupted cleanup can be retried.
        for _, backup, digest in moved:
            _same(backup, digest)
            backup.unlink()
    except BaseException as error:
        pending = []
        for path, backup, digest in reversed(moved):
            try:
                if ri.safe_stat(backup):
                    _same(backup, digest)
                    ri.check(not ri.safe_stat(path), "Destination changed during rollback.")
                    backup.rename(path)
            except Exception:
                pending.append(str(backup))
        if pending:
            raise ri.Blocked("Removal interrupted. Recovery copies were kept:\n" + "\n".join(pending)) from error
        raise

    # No recursive deletes. Only empty folders listed as created by our installer.
    for name in reversed(ri.DIRECTORIES):
        if name in plan.created:
            d = plan.folder / name
            try:
                if ri.safe_stat(d) and d.resolve() == d.absolute():
                    d.rmdir()
            except OSError:
                pass
    ri.check(not any(ri.safe_stat(path) or ri.safe_stat(backup) for path, backup, _ in moved),
             "A file has reappeared. No further changes were made.")
    result = (f"AbfRender removed.\n\nGame folder: {len(plan.owned)} mod files removed.\n"
              f"AbfRender profile: {len(plan.profile)} generated files removed.\n\n"
              "Your saves, game settings, language packs and subscribed mods are intact.")
    if plan.kept:
        result += "\n\nKept customized or shared files: " + ", ".join(plan.kept)
    return result


def self_test():
    # Never enumerate Steam or request a removal in this code path.
    import pefile
    allowed, expected = approved()
    ri.check(pefile.PE and len(allowed) == 1 and len(expected) == 17 and
             generated("Settings.ini", b"[Graphics]\r\nMode=2\r\nReflex=1\r\nMultiplier=1\r\n"
                                       b"DynamicMFG=0\r\nFPSLimit=0\r\n") and
             not generated("Settings.ini", b"[User]\nMode=2") and not generated("Other.ini", b""),
             "Uninstaller self-check failed.")


def run(check_only=False):
    executable = Path(sys.executable) if getattr(sys, "frozen", False) else Path(__file__).resolve()
    plan = review(roots=setup.discover(), local=setup.appdata(), executable=executable)
    if not plan:
        return "No recorded AbfRender installation found. No files were changed.", 2
    if check_only:
        return (f"Ready to remove {len(plan.owned)} game-folder files, {len(plan.profile)} generated "
                f"AbfRender files and the installation record. No files were changed.", 0)
    return remove(plan), 0


def main(argv=None):
    args = list(sys.argv[1:] if argv is None else argv)
    if args == ["--self-test"]:
        try:
            self_test()
            return 0
        except Exception:
            return 1
    if args not in ([], ["--check"], ["--check", "--quiet"]):
        return 1
    # Executing the source directly is always a preview. Only the standalone
    # EXE with no arguments performs the requested single-action uninstall.
    check_only = bool(args) or not getattr(sys, "frozen", False)
    quiet = "--quiet" in args
    handle = None
    try:
        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel.CreateMutexW.restype = ctypes.c_void_p
        kernel.CreateMutexW.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_wchar_p]
        kernel.CloseHandle.argtypes = [ctypes.c_void_p]
        handle = kernel.CreateMutexW(None, False, r"Local\AbfRenderUninstall427410")
        ri.check(handle and ctypes.get_last_error() != 183, "Another uninstaller is already running.")
        message, code = run(check_only)
    except Exception as error:
        code, message = 1, "Removal stopped.\n\n" + str(error)
    finally:
        if handle:
            kernel.CloseHandle(handle)
    if sys.stdout:
        print(message)
    if not quiet and getattr(sys, "frozen", False):
        ctypes.windll.user32.MessageBoxW(None, message, "Abiotic Factor  |  AbfRender Uninstall",
                                         0x30 if code == 1 else 0x40)
    return code


if __name__ == "__main__":
    raise SystemExit(main())
