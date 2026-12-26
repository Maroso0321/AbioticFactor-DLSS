"""Build and check the public pair. Run on Windows from a clean source checkout."""
import os
import sys
from pathlib import Path
import tempfile
import subprocess
import render_install as ri
import helpers
import package_remove
import runtime

VENDOR = Path(os.environ.get("ABF_VENDOR", ri.PROJECT / "vendor")).resolve()
BUILD = ri.PROJECT / "build"


def inputs():
    plugin = BUILD / "AbfRender.asi"
    plan = {ri.PLUGIN: ri.File(plugin, ri.validate_release(plugin)),
            ri.CONFIG: ri.File(ri.INI, ri.sha256(ri.INI).hexdigest())}
    loader = VENDOR / "asi/dinput8.dll"
    ri.check(ri.fingerprint(loader) == ri.LOADER_HASH, "Wrong ASI loader")
    plan[ri.LOADER] = ri.File(loader, ri.LOADER_HASH)
    for name, rel in ri.LICENSES.items():
        f = VENDOR / rel
        ri.check(ri.fingerprint(f), "Missing " + rel)
        plan[ri.NV + name] = ri.File(f, ri.fingerprint(f))
    for name, value in ri.NV_HASHES.items():
        plan[ri.NV + name] = ri.File(b"", value)
    return plan


def hashes():
    return {key: item.digest for key, item in sorted(inputs().items())}


def main():
    from PyInstaller.archive.readers import CArchiveReader
    plan = inputs()
    values = hashes()
    dest = helpers.DEST
    dest.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=BUILD) as tmp:
        w = Path(tmp)
        payload = w / "payload"
        payload.mkdir()
        names = {}
        for index, name in enumerate(sorted(values)):
            if name not in runtime.MEMBERS:
                filename = f"{index:02}.bin"
                plan[name].stage(payload / filename)
                names["payload/" + filename] = values[name]
        ri.check(len(names) == 6, "Unexpected payload")
        preview = runtime.preview(payload, values)
        sdk = VENDOR / runtime.ZIP
        ri.check(sdk.is_file(), "Place official SDK ZIP in vendor before packaging")
        files = runtime.complete(preview, w, sdk, lambda msg: None)
        helpers.verify_cycle(w, files)
        print("Synthetic install, verify and remove passed", flush=True)
        (w / "setup_payload.py").write_text(f"HASHES = {values!r}\n", encoding="utf8")
        (w / "setup.ico").write_bytes(helpers.icon())
        env = dict(os.environ, PYINSTALLER_CONFIG_DIR=str(w / "cache"), PYTHONDONTWRITEBYTECODE="1")
        env.pop("PYTHONPATH", None)
        cmd = [sys.executable, "-I", "-X", "utf8", "-m", "PyInstaller", "--onefile",
               "--windowed", "--noupx", "--log-level", "WARN", "--name", dest.stem,
               "--icon", str(w / "setup.ico"), "--specpath", str(w), "--distpath", str(w / "dist"),
               "--workpath", str(w / "work"), "--paths", str(w), "--add-data", str(payload) + ":payload",
               str(ri.PROJECT / "pack/standalone_setup.py")]
        subprocess.run(cmd, cwd=w, env=env, check=True)
        candidate = w / "dist" / dest.name
        arc = CArchiveReader(str(candidate))
        actual = {k.replace("\\", "/"): ri.sha256(arc.extract(k)).hexdigest()
                  for k in arc.toc if k.startswith("payload")}
        ri.check(actual == names, "Embedded payload mismatch")
        ri.check(not any(Path(k).name in ri.NV_HASHES for k in arc.toc), "Unexpected SDK file")
        helpers.smoke_test(candidate, w)
        ri.check(values == hashes(), "Build inputs changed")
        package_remove.build(package_remove.ENTRY, package_remove.DEST, BUILD)
        candidate.replace(dest)
        print("Setup self-test passed", ri.fingerprint(dest))


if __name__ == "__main__":
    main()
