#!/usr/bin/env python3
"""Build and verify the standalone release without touching the owner's GUI projects."""
import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET
from zipfile import ZipFile

from flash_layout import APP_OFFSET, FLASH_BYTES, verify_mcs, write_header
from image_pack import check_bram, pack

ROOT = Path(__file__).resolve().parents[1]
OUT = Path(os.environ.get("BOOT_BUILD_DIR", ROOT / "build/boot")).resolve()
SCRIPTS = ROOT / "hardware/scripts/boot"
NAMES = ("fpga_bootloader", "ddr_firmware")


def tool(name):
    base = os.environ.get("AMD_ROOT")
    group = "Vitis" if name == "vitis" else "Vivado"
    fallback = str(Path(base) / group / "bin" / name) if base else name
    override = os.environ.get(name.upper(), "")
    path = shutil.which(override if override and override != name else fallback)
    if not path:
        raise SystemExit(f"Set AMD_ROOT to the 2025.2 installation or set {name.upper()}")
    return path


def digest(data):
    return hashlib.sha256(data).hexdigest()


def fingerprint(paths):
    h = hashlib.sha256()
    for path in sorted(paths):
        h.update(path.relative_to(ROOT).as_posix().encode() + b"\0")
        h.update(path.read_bytes())
    return h.hexdigest()


def launch(args, directory, log, env=None):
    print(f"{log} in {directory}", flush=True)
    logpath = directory / log
    with logpath.open("w") as stream:
        status = subprocess.run(list(map(str, args)), cwd=directory, stdout=stream,
                                stderr=subprocess.STDOUT, env=env)
    if status.returncode:
        tail = logpath.read_text(errors="replace").splitlines()[-16:]
        raise SystemExit(f"{logpath}\n" + "\n".join(tail))


def vivado(script, directory, *args):
    launch([tool("vivado"), "-mode", "batch", "-nojournal", "-notrace", "-log", script + ".log",
            "-source", SCRIPTS / (script + ".tcl"), "-tclargs", *args],
           directory, script + ".console.log")


def check_hardware(hw, instruction_port="M_AXI_IP"):
    """Keep the boot map invariant; cached variants explicitly select M_AXI_IC."""
    bit = hw / "artix7_cnn.runs/impl_1/design_1_wrapper.bit"
    with ZipFile(hw / "routed.xsa") as routed, ZipFile(hw / "platform.xsa") as platform:
        hwh = routed.read("design_1.hwh")
        bit_members = [name for name in routed.namelist() if name.endswith(".bit")]
        if len(bit_members) != 1 or routed.read(bit_members[0]) != bit.read_bytes():
            raise ValueError("bitstream differs from routed XSA")
        cpu = ".//MODULE[@INSTANCE='microblaze_0']/MEMORYMAP/MEMRANGE"
        maps = lambda xml: {(s.get("INSTANCE"), s.get("MASTERBUSINTERFACE"),
                              int(s.get("BASEVALUE"), 0), int(s.get("HIGHVALUE"), 0))
                             for s in ET.fromstring(xml).findall(cpu)}
        ranges = maps(hwh)
        if ranges != maps(platform.read("design_1.hwh")):
            raise ValueError("platform and routed memory maps differ")
        for name, base in (("axi_quad_spi_0", 0x44a00000), ("boot_gpio", 0x40000000),
                           ("axi_ethernetlite_0", 0x40e00000), ("axi_uartlite_0", 0x40600000),
                           ("microblaze_0_axi_intc", 0x41200000)):
            if (name, "M_AXI_DP", base, base + 65535) not in ranges:
                raise ValueError(f"missing peripheral {name}")
        for port in ("M_AXI_DP", instruction_port):
            if ("mig_7series_0", port, 0x80000000, 0x87ffffff) not in ranges:
                raise ValueError(f"missing DDR2 path on {port}")
        for port in ("DLMB", "ILMB"):
            if not any(p == port and a == 0 and b == 0x1ffff for _, p, a, b in ranges):
                raise ValueError(f"missing BRAM path on {port}")
    mmi = ET.parse(hw / "routed.mmi")
    processors = mmi.findall("Processor")
    if (len(processors) != 1 or processors[0].get("Endianness") != "Little"
            or not any(int(s.get("Begin")) == 0 and int(s.get("End")) == 131071
                       for s in processors[0].findall("AddressSpace"))):
        raise ValueError("unexpected MMI processor or physical BRAM geometry")
    return bit, processors[0].attrib["InstPath"]


def hardware_key():
    sources = [SCRIPTS / "add_boot_hardware.tcl", SCRIPTS / "build_hardware.tcl",
               ROOT / "hardware/rtl/boot_status.v"]
    sources += list((ROOT / "hardware/rtl/ethernet").glob("*.v"))
    sources += list((ROOT / "hardware/constraints").glob("*.xdc"))
    sources += [p for p in (ROOT / "hardware/boot/base").rglob("*") if p.is_file()]
    return fingerprint(sources)


def hardware():
    key = hardware_key()
    receipt = OUT / "hardware.json"
    if receipt.is_file():
        data = json.loads(receipt.read_text())
        hw = OUT / data["directory"]
        if data["inputs"] == key and (hw / "routed.xsa").is_file():
            check_hardware(hw)
            return hw
    hw = Path(tempfile.mkdtemp(prefix="hardware-", dir=OUT))
    vivado("build_hardware", hw, hw, os.environ.get("JOBS", "4"))
    check_hardware(hw)
    receipt.write_text(json.dumps({"inputs": key, "directory": hw.name}) + "\n")
    return hw


def build_apps(hw, release):
    write_header(release / "boot_layout.h")
    workspace = release / "vitis"
    env = dict(os.environ, BOOT_WORKSPACE=str(workspace), BOOT_XSA=str(hw / "routed.xsa"),
               BOOT_GENERATED=str(release), BOOT_VITIS_STAGE="all",
               XILINX_VITIS_DATA_DIR=str(release / "vitis-data"))
    launch([tool("vitis"), "-s", ROOT / "firmware/scripts/build_boot_apps.py"], release, "vitis.log", env)
    platform = workspace / "nexys_a7_platform/export/nexys_a7_platform/hw/routed.xsa"
    if platform.read_bytes() != (hw / "routed.xsa").read_bytes():
        raise ValueError("Vitis platform XSA differs from routed hardware")
    for name in NAMES:
        shutil.copyfile(workspace / name / "build" / (name + ".elf"), release / (name + ".elf"))


def build():
    hw = hardware()
    bit, processor = check_hardware(hw)
    release = Path(tempfile.mkdtemp(prefix="release-", dir=OUT))
    build_apps(hw, release)
    boot = release / "fpga_bootloader.elf"
    footprint = check_bram(boot.read_bytes())
    image = pack((release / "ddr_firmware.elf").read_bytes())
    app = release / "application.img"
    app.write_bytes(image)
    launch([tool("updatemem"), "-meminfo", hw / "routed.mmi", "-data", boot, "-bit", bit,
            "-proc", processor, "-out", release / "boot.bit"], release, "updatemem.log")
    if (release / "boot.bit").read_bytes() == bit.read_bytes():
        raise ValueError("bootloader embedding did not change the bitstream")
    vivado("pack_flash", release, release / "boot.bit", app, hex(APP_OFFSET), FLASH_BYTES >> 20, release)
    verify_mcs(release / "nexys_a7.mcs", (release / "configuration.bin").read_bytes(), image)
    files = ["fpga_bootloader.elf", "ddr_firmware.elf", "application.img", "boot.bit", "configuration.bin", "nexys_a7.mcs"]
    manifest = {"bram_bytes": footprint, "hardware": hw.name, "processor": processor,
                "routed_xsa_sha256": digest((hw / "routed.xsa").read_bytes()),
                "sha256": {n: digest((release / n).read_bytes()) for n in files}}
    (release / "release.json").write_text(json.dumps(manifest, indent=2) + "\n")
    # A previous release stays usable during a failed or interrupted rebuild.
    link = release / "current-link"
    link.symlink_to(release.name)
    os.replace(link, OUT / "current")
    print(f"Validated {OUT / 'current/nexys_a7.mcs'}; BRAM {footprint}/131072 bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("target", choices=("hardware", "all"), default="all", nargs="?")
    args = parser.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    with (OUT / ".build.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if args.target == "hardware":
            print(hardware())
        else:
            build()
