#!/usr/bin/env python3
"""Package a verified accelerator release as a self-contained board installer."""
import argparse
import hashlib
import json
from pathlib import Path
import re
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED

from flash_layout import verify_mcs

ROOT = Path(__file__).resolve().parents[1]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--version", required=True)
    parser.add_argument("--release", type=Path, default=ROOT / "build/accelerator/current")
    parser.add_argument("--output", type=Path, default=ROOT / "releases")
    args = parser.parse_args()
    if not re.fullmatch(r"v[0-9]+\.[0-9]+\.[0-9]+(?:-[A-Za-z0-9.-]+)?", args.version):
        parser.error("version must be a safe vMAJOR.MINOR.PATCH tag")
    release = args.release.resolve()
    manifest = json.loads((release / "release.json").read_text())
    payload = {}
    for name, expected in manifest["sha256"].items():
        if Path(name).name != name:
            raise ValueError("artifact names must be plain filenames")
        data = (release / name).read_bytes()
        if digest(data) != expected:
            raise ValueError(f"release artifact changed: {name}")
        payload[name] = data
    verify_mcs(release / "nexys_a7.mcs", payload["configuration.bin"], payload["application.img"])
    payload["release.json"] = (release / "release.json").read_bytes()
    for name, source in {
        "README.md": "releases/INSTALL.md",
        "program.sh": "releases/program.sh",
        "NOTICES.txt": "releases/NOTICES.txt",
        "LICENSE": "LICENSE",
        "board.tcl": "hardware/scripts/boot/board.tcl",
    }.items():
        payload[name] = (ROOT / source).read_bytes()
    payload["version.json"] = (json.dumps({
        "version": args.version, "source_tag": args.version,
        "repository": "https://github.com/burdursis/cnn-web",
        "device": "xc7a100tcsg324-1", "abi": "0.2", "tools": "2025.2",
        "model_preparation": "startup-before-http",
    }, indent=2) + "\n").encode()
    payload["SHA256SUMS"] = "".join(
        f"{digest(data)}  {name}\n" for name, data in sorted(payload.items())
    ).encode()
    args.output.mkdir(parents=True, exist_ok=True)
    stem = f"nexys-a7-resident-model-{args.version}"
    archive = args.output / (stem + ".zip")
    with ZipFile(archive, "w", compression=ZIP_DEFLATED, compresslevel=9) as zipped:
        for name, data in sorted(payload.items()):
            info = ZipInfo(f"{stem}/{name}")
            info.compress_type = ZIP_DEFLATED
            info.external_attr = (0o100755 if name == "program.sh" else 0o100644) << 16
            zipped.writestr(info, data, compresslevel=9)
    # Verify bytes and checksums after compression, not just before packaging.
    with ZipFile(archive) as zipped:
        for name, data in payload.items():
            if zipped.read(f"{stem}/{name}") != data:
                raise ValueError(f"archive verification failed: {name}")
    checksum = archive.with_suffix(".zip.sha256")
    checksum.write_text(f"{digest(archive.read_bytes())}  {archive.name}\n")
    print(f"Verified installer: {archive} ({archive.stat().st_size} bytes)")
    print(checksum)


if __name__ == "__main__":
    main()
