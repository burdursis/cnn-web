#!/usr/bin/env python3
"""Small, standard-library-only build entry point. All outputs live in build/."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
from zipfile import BadZipFile, ZipFile

ROOT = Path(__file__).resolve().parents[1]
APP = os.environ.get("APP", "hello_microblaze")
BUILD = ROOT / "build"
if APP == "axi_diag":
    BUILD = BUILD / APP
BIT = BUILD / "hardware/artix7_cnn.runs/impl_1/design_1_wrapper.bit"
XSA = BUILD / "export/design_1_wrapper.xsa"
ELF = BUILD / "firmware" / f"{APP}.elf"
RECEIPT = ELF.with_suffix(".inputs.json")


def fail(message):
    raise RuntimeError(message)


def safe_build():
    if BUILD.resolve() != BUILD:
        fail("Refusing symlinked build directory")
    BUILD.mkdir(parents=True, exist_ok=True)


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


def file_hash(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def verify_handoff():
    with ZipFile(XSA) as archive:
        if hashlib.sha256(archive.read(BIT.name)).hexdigest() != file_hash(BIT):
            fail("The XSA contains a different bitstream from impl_1")
        hwh = ET.fromstring(archive.read("design_1.hwh"))
    cpu_map = hwh.findall(".//MODULE[@INSTANCE='microblaze_0']/MEMORYMAP/MEMRANGE")
    ranges = {s.get("INSTANCE"): (int(s.get("BASEVALUE"), 0), int(s.get("HIGHVALUE"), 0))
              for s in cpu_map if s.get("MASTERBUSINTERFACE") == "M_AXI_DP"
              and s.get("IS_DATA") == "TRUE"}
    for instance, base in (("axi_uartlite_0", 0x40600000), ("axi_ethernetlite_0", 0x40E00000),
                           ("microblaze_0_axi_intc", 0x41200000)):
        if ranges.get(instance) != (base, base + 0xffff):
            fail(f"XSA lacks the expected microblaze_0/M_AXI_DP mapping for {instance}")


def hardware(project_only=False):
    tool("VIVADO")
    safe_build()
    stamp = BUILD / "hardware.inputs"
    built = BUILD / "hardware.success"
    signature = fingerprint()
    if (project_only or not stamp.exists() or stamp.read_text() != signature
            or not BIT.is_file() or not built.is_file() or built.read_text() != file_hash(BIT)):
        remove_tree(BUILD / "hardware")
        for marker in [stamp, built]:
            marker.unlink(missing_ok=True)
        vivado("create_project" if project_only else "build_bitstream")
        if not project_only:
            if not BIT.is_file():
                fail("Vivado exited without producing the expected bitstream")
            stamp.write_text(signature)
            built.write_text(file_hash(BIT))
    else:
        print("Hardware inputs unchanged; using validated build.")


def xsa():
    hardware()
    vivado("export_xsa")
    if not XSA.is_file():
        fail("Vivado exited without producing the XSA")
    verify_handoff()


def firmware():
    tool("VITIS")
    xsa()
    remove_tree(BUILD / "vitis")
    RECEIPT.unlink(missing_ok=True)
    ELF.unlink(missing_ok=True)
    run([tool("VITIS"), "-s", ROOT / "firmware/scripts/build_firmware.py"], "firmware.log")
    if not ELF.is_file():
        fail(f"Vitis exited without producing {ELF}. See {BUILD / 'firmware.log'}")
    platform = BUILD / "vitis/nexys_a7_platform/export/nexys_a7_platform/hw"
    if file_hash(platform / XSA.name) != file_hash(XSA):
        fail("The Vitis platform was built from a different XSA")
    RECEIPT.write_text(json.dumps({"xsa": file_hash(XSA), "elf": file_hash(ELF)}) + "\n")


def main():
    if APP not in ("hello_microblaze", "axi_diag"):
        fail("APP must be hello_microblaze or axi_diag")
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
        if not all(p.is_file() for p in (BIT, XSA, ELF, RECEIPT)):
            fail(f"Run make firmware APP={APP} first to build a matched bitstream and ELF")
        verify_handoff()
        if json.loads(RECEIPT.read_text()) != {"xsa": file_hash(XSA), "elf": file_hash(ELF)}:
            fail(f"XSA or ELF changed since the platform build. Run make firmware APP={APP}")
        run([tool("XSDB"), ROOT / "firmware/scripts/download.tcl", BIT, ELF], "download.log")
    else:
        fail(f"Unknown target: {action}")


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, OSError, subprocess.SubprocessError, BadZipFile, KeyError,
            ValueError, ET.ParseError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        sys.exit(1)
