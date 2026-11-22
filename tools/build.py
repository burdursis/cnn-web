#!/usr/bin/env python3
"""Small, standard-library-only build entry point. All outputs live in build/."""
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
BIT = BUILD / "hardware/artix7_cnn.runs/impl_1/design_1_wrapper.bit"
XSA = BUILD / "export/design_1_wrapper.xsa"


def fail(message):
    raise RuntimeError(message)


def safe_build():
    if BUILD.is_symlink() or BUILD.resolve() != ROOT / "build":
        fail("Refusing symlinked build directory")
    BUILD.mkdir(exist_ok=True)


def remove_tree(path):
    safe_build()
    if path.is_symlink() or not path.resolve().is_relative_to(BUILD):
        fail(f"Refusing to remove path outside build: {path}")
    if path.exists():
        shutil.rmtree(path)


def tool(name):
    value = os.environ.get(name, name.lower())
    found = shutil.which(value)
    if not found:
        fail(f"{name} not found: {value}. Source the 2025.2 settings64.sh or set {name}=/path/to/{name.lower()}")
    return found


def run(args, log):
    safe_build()
    env = os.environ.copy()
    env["XILINX_VITIS_DATA_DIR"] = str(BUILD / "vitis-data")
    print("Running:", " ".join(map(str, args)), flush=True)
    with (BUILD / log).open("w") as out:
        result = subprocess.run(list(map(str, args)), cwd=BUILD, env=env,
                                stdout=out, stderr=subprocess.STDOUT)
    if result.returncode:
        fail(f"Command failed ({result.returncode}). See {BUILD / log}\n" +
             "\n".join((BUILD / log).read_text(errors="replace").splitlines()[-20:]))
    print(f"Log: {BUILD / log}", flush=True)


def vivado(script):
    run([tool("VIVADO"), "-mode", "batch", "-notrace", "-nojournal",
         "-log", f"{script}.log", "-source", ROOT / "hardware/scripts" / f"{script}.tcl"],
        f"{script}.console.log")


def fingerprint():
    digest = hashlib.sha256()
    paths = [p for p in (ROOT / "hardware").rglob("*") if p.is_file()]
    paths.append(Path(__file__).resolve())
    for path in sorted(paths):
        digest.update(str(path.relative_to(ROOT)).encode())
        digest.update(path.read_bytes())
    return digest.hexdigest()


def hardware(project_only=False):
    tool("VIVADO")
    safe_build()
    stamp = BUILD / "hardware.inputs"
    built = BUILD / "hardware.success"
    signature = fingerprint()
    if project_only or not stamp.exists() or stamp.read_text() != signature or not BIT.exists() or not built.exists():
        remove_tree(BUILD / "hardware")
        for marker in [stamp, built]:
            marker.unlink(missing_ok=True)
        vivado("create_project" if project_only else "build_bitstream")
        if not project_only:
            if not BIT.is_file():
                fail("Vivado exited without producing the expected bitstream")
            stamp.write_text(signature)
            built.write_text("Synthesis, implementation and setup/hold checks passed.\n")
    else:
        print("Hardware inputs unchanged; using validated build.")


def xsa():
    hardware()
    vivado("export_xsa")
    if not XSA.is_file():
        fail("Vivado exited without producing the XSA")


def firmware():
    tool("VITIS")
    xsa()
    remove_tree(BUILD / "vitis")
    (BUILD / "firmware/hello_microblaze.elf").unlink(missing_ok=True)
    run([tool("VITIS"), "-s", ROOT / "firmware/scripts/build_firmware.py"], "firmware.log")
    if not (BUILD / "firmware/hello_microblaze.elf").is_file():
        fail("Vitis exited without producing a firmware ELF. See build/firmware.log")


def main():
    if len(sys.argv) != 2:
        fail("Usage: tools/build.py project|hardware|xsa|firmware|download|clean")
    action = sys.argv[1]
    if action == "clean":
        remove_tree(BUILD)
    elif action == "project":
        hardware(project_only=True)
    elif action == "hardware":
        hardware()
    elif action == "xsa":
        xsa()
    elif action == "firmware":
        firmware()
    elif action == "download":
        elf = BUILD / "firmware/hello_microblaze.elf"
        if not BIT.is_file() or not elf.is_file():
            fail("Run make firmware first; both bitstream and ELF are required")
        run([tool("XSDB"), ROOT / "firmware/scripts/download.tcl", BIT, elf], "download.log")
    else:
        fail(f"Unknown target: {action}")


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, OSError, subprocess.SubprocessError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        sys.exit(1)
