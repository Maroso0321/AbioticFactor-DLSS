"""Package the Windows removal tool with a hash-only inventory of the public release."""
from __future__ import annotations

from io import BytesIO
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
from zipfile import ZipFile

import render_install as ri
from render_install import PROJECT, check, fingerprint, safe_stat


BUILD = PROJECT / "build"
ENTRY = PROJECT / "pack/standalone_remove.py"
DEST = BUILD / "standalone/AbfRender-Uninstall.exe"
EXCLUDE = ("runtime", "tkinter", "_tkinter", "setup_payload", "standalone_setup", "render_setup",
           "package_setup", "package_render", "package_remove")
# Python's Windows runtime and its native standard-library dependencies only.
RUNTIME_DLL = re.compile(
    r"(?:api-ms-win-(?:core|crt)-[\w-]+|(?:msvcp|vcruntime)\d+(?:_\d+)?|ucrtbase|python\d+"
    r"|lib(?:ffi|crypto|ssl)-[\w-]+)\.dll", re.I)


def icon():
    """Original white bin on an orange-red tile, distinct from the green setup icon."""
    images = []
    for size in (16, 24, 32, 48, 64, 128, 256):
        pixels = bytearray()
        for y in reversed(range(size)):
            level = (y + .5) / size
            red = (round(53 - 10 * level), round(111 - 59 * level), round(252 - 54 * level), 255)
            for x in range(size):
                dx = abs((x + .5) / size - .5)
                corner = max(0, dx - .30) ** 2 + max(0, abs(level - .5) - .30) ** 2
                lid = (dx < .11 and .155 < level < .25) or (dx < .306 and .23 <= level < .315)
                body = .36 < level < .84 and dx < .255 - .078 * (level - .36)
                slot = .44 < level < .755 and .055 < dx < .117
                if corner > .20 ** 2:
                    pixels.extend((0, 0, 0, 0))
                elif lid or (body and not slot):
                    pixels.extend((236, 249, 255, 255))
                else:
                    pixels.extend(red)
        mask = bytes(((size + 31) // 32) * 4 * size)
        header = struct.pack("<IIIHHIIIIII", 40, size, size * 2, 1, 32, 0, len(pixels), 0, 0, 0, 0)
        images.append((size % 256, header + pixels + mask))
    index = bytearray(struct.pack("<HHH", 0, 1, len(images)))
    offset = 6 + 16 * len(images)
    for size, data in images:
        index.extend(struct.pack("<BBBBHHII", size, size, 0, 0, 1, 32, len(data), offset))
        offset += len(data)
    return bytes(index) + b"".join(data for _, data in images)


def inventory_source():
    from package import hashes
    values = hashes()
    plugin = values.pop(ri.PLUGIN)
    return f"ALLOWED_ASI = ({plugin!r},)\nEXPECTED = {values!r}\n"


def check_archive(path, inventory=None):
    """Allow the removal entry point, bootloader, Python, PE parsing and shared local checks."""
    from PyInstaller.archive.readers import CArchiveReader

    archive = CArchiveReader(str(path))
    required = {"standalone_remove", "base_library.zip", "PYZ.pyz"}
    check(required <= archive.toc.keys(), f"Not an AbfRender removal tool: {path}")
    for name, record in archive.toc.items():
        kind = record[-1]
        valid = False
        if kind == "s":
            valid = name in ("standalone_remove", "pyiboot01_bootstrap") or name.startswith("pyi_rth_")
        elif kind == "m":
            valid = name == "struct" or name.startswith("pyimod")
        elif kind == "b":
            valid = name == "base_library.zip" or RUNTIME_DLL.fullmatch(name) or (
                name.endswith(".pyd") and name[:-4] in sys.stdlib_module_names and name != "_tkinter.pyd")
        elif kind == "z":
            valid = name == "PYZ.pyz"
        check(valid and "/" not in name and "\\" not in name, f"Unexpected uninstaller file: {name}")
    with ZipFile(BytesIO(archive.extract("base_library.zip"))) as library:
        for name in library.namelist():
            module = name.split("/", 1)[0].split(".", 1)[0]
            check(name.endswith(".pyc") and module in sys.stdlib_module_names,
                  f"Unexpected Python base file: {name}")
    pyz = archive.open_embedded_archive("PYZ.pyz")
    modules = {key.split(".", 1)[0] for key in pyz.toc}
    allowed = sys.stdlib_module_names | {"pefile", "ordlookup", "render_install", "standalone_install", "remove_hashes"}
    unexpected = modules - allowed | (modules & set(EXCLUDE))
    check(not unexpected, f"Unexpected uninstaller modules: {sorted(unexpected)}")
    check({"pefile", "remove_hashes"} <= modules, "Missing removal verification code")
    if inventory is not None:
        packed = pyz.extract("remove_hashes")
        expected = compile(inventory, "remove_hashes.py", "exec", dont_inherit=True)
        check(packed.co_code == expected.co_code and packed.co_names == expected.co_names
              and packed.co_consts == expected.co_consts, "Packed inventory differs from the validated hashes")


def self_test(exe, scratch):
    env = {key: os.environ[key] for key in ("SYSTEMROOT", "WINDIR", "COMSPEC") if key in os.environ}
    env.update(TEMP=str(scratch), TMP=str(scratch), APPDATA=str(scratch / "roaming"),
               LOCALAPPDATA=str(scratch / "local"), USERPROFILE=str(scratch / "profile"),
               PATH=str(Path(env["SYSTEMROOT"]) / "System32"))
    hidden = subprocess.STARTUPINFO()
    hidden.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    hidden.wShowWindow = subprocess.SW_HIDE
    subprocess.run([str(exe), "--self-test"], cwd=exe.parent, env=env, check=True, timeout=90,
                   startupinfo=hidden, creationflags=subprocess.CREATE_NO_WINDOW, stdin=subprocess.DEVNULL)


def build(entry, destination, scratch):
    check(os.name == "nt" and struct.calcsize("P") == 8, "Use a Windows x64 Python environment.")
    check(entry.stem == "standalone_remove" and destination.name == DEST.name, "Wrong removal build target")
    check(safe_stat(scratch) and scratch.is_dir(), "Missing build directory")
    safe_stat(destination.parent)
    previous = fingerprint(destination)
    if previous:
        check_archive(destination)
    sources = (entry, entry.with_name("render_install.py"), entry.with_name("standalone_install.py"))
    before = {file: fingerprint(file) for file in sources}
    check(before[entry], "Missing standalone_remove.py")
    inventory = inventory_source()
    with tempfile.TemporaryDirectory(prefix="remove-", dir=scratch) as directory:
        work = Path(directory)
        (work / "remove_hashes.py").write_text(inventory, encoding="utf8")
        mark = work / "remove.ico"
        mark.write_bytes(icon())
        env = os.environ.copy()
        env.pop("PYTHONPATH", None)
        env.update(PYINSTALLER_CONFIG_DIR=str(work / "cache"), PYTHONDONTWRITEBYTECODE="1")
        command = [sys.executable, "-I", "-X", "utf8", "-m", "PyInstaller",
                   "--onefile", "--windowed", "--noupx", "--log-level", "WARN",
                   "--name", destination.stem, "--icon", str(mark), "--specpath", str(work),
                   "--distpath", str(work / "dist"), "--workpath", str(work / "work"),
                   "--paths", str(work), "--hidden-import", "pefile", "--hidden-import", "remove_hashes"]
        for name in EXCLUDE:
            command.extend(("--exclude-module", name))
        subprocess.run([*command, str(entry)], cwd=work, env=env, check=True)
        candidate = work / "dist" / destination.name
        digest = fingerprint(candidate)
        check_archive(candidate, inventory)
        self_test(candidate, work)
        check(inventory_source() == inventory, "Release files changed during packaging")
        check(all(fingerprint(file) == value for file, value in before.items()),
              "Removal sources changed during the build")
        safe_stat(destination.parent)
        check(fingerprint(candidate) == digest and fingerprint(destination) == previous,
              "Output changed during verification")
        destination.parent.mkdir(exist_ok=True)
        candidate.replace(destination)
    print("Removal-only archive and hidden self-test passed.")
    print(f"EXE SHA-256: {digest}\n{destination}")


if __name__ == "__main__":
    if len(sys.argv) != 1:
        raise SystemExit("Usage: python tools/package_remove.py")
    build(ENTRY, DEST, BUILD)
