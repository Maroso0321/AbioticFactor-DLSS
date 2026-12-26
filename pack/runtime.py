"""Acquire exact production runtime members from the publisher after confirmation."""
from hashlib import sha256
from pathlib import Path
from urllib.request import urlopen, Request
from zipfile import ZipFile
import shutil
import sys
import tempfile
import render_install as ri

ZIP = "streamline-sdk-v2.14.16.zip"
URL = "https://github.com/NVIDIA-RTX/Streamline/releases/download/v2.14.16/" + ZIP
SIZE = 276016170
DIGEST = "32041e51db0cab709a271b72a352281b690c2abbd669a827809401a5dd23956b"
MEMBERS = {ri.NV + n: "bin/x64/" + n for n in ri.NV_HASHES}
MEMBERS.update({ri.NV + name: p[len("streamline/"):] for name, p in ri.LICENSES.items()
                if p.startswith("streamline/")})


def preview(folder, hashes):
    ri.check(set(hashes) == ri.OWNED and len(MEMBERS) == 12, "Invalid setup manifest")
    plan = {}
    for i, name in enumerate(sorted(hashes)):
        path = folder / f"{i:02}.bin"
        digest = hashes[name]
        if name in MEMBERS:
            ri.check(not path.exists(), "Unexpected runtime in installer")
            plan[name] = ri.File(b"", digest)  # comparison only, never used for installation
        else:
            actual = ri.validate_release(path) if name == ri.PLUGIN else ri.fingerprint(path)
            ri.check(actual == digest, f"Invalid setup component {name}")
            plan[name] = ri.File(path, digest)
    return plan


def acquire(dst, local, progress):
    if local.is_file():
        stream = local.open("rb")
    else:
        try:
            stream = urlopen(Request(URL, headers={"User-Agent": "AbfRender-Setup/0.1"}), timeout=45)
        except OSError as ex:
            raise ri.Blocked(f"Download failed. Put the official {ZIP} beside Setup and retry.") from ex
    with stream, dst.open("xb") as out:
        if hasattr(stream, "geturl"):
            ri.check(stream.geturl().startswith("https://"), "Secure download required.")
        total, last = 0, -1
        digest = sha256()
        while data := stream.read(1024 * 1024):
            total += len(data)
            ri.check(total <= SIZE, "Unexpected download size")
            digest.update(data)
            out.write(data)
            percent = total * 100 // SIZE
            if percent != last:
                progress(f"NVIDIA Streamline 2.14.16   /   {percent}%")
                last = percent
    ri.check(total == SIZE and digest.hexdigest() == DIGEST, "Streamline ZIP verification failed. Check the official archive.")


def complete(plan, directory, local, progress):
    archive = directory / ZIP
    acquire(archive, local, progress)
    progress("Checking runtime files…")
    result = dict(plan)
    with ZipFile(archive) as z:
        for index, (name, member) in enumerate(MEMBERS.items()):
            path = directory / f"{index}.dat"
            with z.open(member) as src, path.open("xb") as out:
                shutil.copyfileobj(src, out)
            ri.check(ri.fingerprint(path) == plan[name].digest, "Unexpected SDK file " + member)
            result[name] = ri.File(path, plan[name].digest)
    return result


def install(target, progress):
    import standalone_install as setup
    target.refresh()
    ri.ensure_closed()
    plan = setup.bundled_payload()
    with tempfile.TemporaryDirectory(prefix="AbfRender-") as tmp:
        files = complete(plan, Path(tmp), Path(sys.executable).with_name(ZIP), progress)
        progress("Installing verified files…")
        setup.run_action(target, "install", lambda: files)
