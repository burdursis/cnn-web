#!/usr/bin/env python3
"""Isolated AI64 build. Uses preserved boot firmware/flash interfaces; no programming."""
import argparse
import json
import os
from pathlib import Path
import shutil
import tempfile
from zipfile import ZipFile
import boot_build as boot
from flash_layout import write_header, verify_mcs, APP_OFFSET, FLASH_BYTES
from image_pack import pack, check_bram

ROOT = boot.ROOT
OUT = ROOT / "build/accelerator"


def key():
    paths = list((ROOT / "hardware/accelerator/rtl").glob("*"))
    paths += [ROOT / "hardware/accelerator/build_hardware.tcl"]
    return boot.digest((boot.hardware_key() + boot.fingerprint(paths)).encode())


def validate_extra(hw, routed=False):
    path = hw / ("routed.xsa" if routed else "platform.xsa")
    with ZipFile(path) as archive:
        import xml.etree.ElementTree as ET
        xml = ET.fromstring(archive.read("design_1.hwh"))
        entries = xml.findall(".//MODULE[@INSTANCE='microblaze_0']/MEMORYMAP/MEMRANGE")
        require = any(e.get("INSTANCE") == "ai_tile_0" and e.get("MASTERBUSINTERFACE") == "M_AXI_DP" and
                      int(e.get("BASEVALUE"), 0) == 0x44b00000 and int(e.get("HIGHVALUE"), 0) == 0x44b0ffff for e in entries)
        if not require:
            raise ValueError("XSA does not map AI64 at the expected data-only peripheral aperture")
        if not any(e.get("INSTANCE") == "ai_ops_0" and e.get("MASTERBUSINTERFACE") == "M_AXI_DP" and
                   int(e.get("BASEVALUE"), 0) == 0x44b10000 and int(e.get("HIGHVALUE"), 0) == 0x44b1ffff for e in entries):
            raise ValueError("XSA does not map the numerical operator engine")
        if any(e.get("INSTANCE") == "ai_ops_0" and e.get("MASTERBUSINTERFACE") != "M_AXI_DP" for e in entries):
            raise ValueError("operator scratch must not be mapped as instruction memory")
        if any(e.get("INSTANCE") == "ai_tile_0" and e.get("MASTERBUSINTERFACE") != "M_AXI_DP" for e in entries):
            raise ValueError("AI64 must not be mapped as instruction memory")
        if not any(e.get("INSTANCE") == "mig_7series_0" and e.get("MASTERBUSINTERFACE") == "M_AXI_IC" and
                   int(e.get("BASEVALUE"), 0) == 0x80000000 and int(e.get("HIGHVALUE"), 0) == 0x87ffffff for e in entries):
            raise ValueError("missing cached DDR instruction path")
        params = {p.get("NAME"): p.get("VALUE") for p in xml.findall(".//MODULE[@INSTANCE='microblaze_0']/PARAMETERS/PARAMETER")}
        if int(params["C_USE_ICACHE"], 0) != 1 or int(params["C_USE_DCACHE"], 0) != 0:
            raise ValueError("AI64 expects instruction cache enabled and data cache disabled")


def flash_image():
    """Package, verify every byte, then select the persistent release candidate.

    This function never programs the board. An immutable release directory
    prevents later builds from changing the MCS selected for programming.
    """
    generated = OUT / "firmware"
    record = json.loads((generated / "release.json").read_text())
    for name, expected in record["sha256"].items():
        if boot.digest((generated / name).read_bytes()) != expected:
            raise ValueError(f"Release artifact changed: {name}; rebuild release first")

    release = Path(tempfile.mkdtemp(prefix="flash-release-", dir=OUT))
    for name in record["sha256"]:
        shutil.copy2(generated / name, release / name)

    boot.vivado("pack_flash", release, release / "boot.bit", release / "application.img",
                hex(APP_OFFSET), FLASH_BYTES >> 20, release)
    verify_mcs(release / "nexys_a7.mcs", (release / "configuration.bin").read_bytes(),
               (release / "application.img").read_bytes())
    for name in ("configuration.bin", "nexys_a7.mcs"):
        record["sha256"][name] = boot.digest((release / name).read_bytes())
    (release / "release.json").write_text(json.dumps(record, indent=2) + "\n")

    # Keep the previous validated package selected until its replacement is complete.
    link = release / "current-link"
    link.symlink_to(release.name)
    os.replace(link, OUT / "current")
    print(f"Validated persistent image: {OUT / 'current/nexys_a7.mcs'}")
    print("Packaging only: no flash programming performed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stage", choices=("hardware", "platform", "firmware", "release", "flash-image"))
    parser.add_argument("--hardware", type=Path)
    parser.add_argument("--amd-root", type=Path)
    args = parser.parse_args()
    if args.amd_root:
        os.environ["AMD_ROOT"] = str(args.amd_root)
    OUT.mkdir(parents=True, exist_ok=True)
    if args.stage == "flash-image":
        flash_image()
        return
    receipt = OUT / "hardware.json"
    if args.stage == "hardware":
        if receipt.exists():
            record = json.loads(receipt.read_text())
            if record["inputs"] == key():
                hw = OUT / record["directory"]
                boot.check_hardware(hw, instruction_port="M_AXI_IC")
                validate_extra(hw, True)
                print(hw)
                return
        hw = Path(tempfile.mkdtemp(prefix="hardware-", dir=OUT))
        boot.launch([boot.tool("vivado"), "-mode", "batch", "-nojournal", "-notrace", "-source",
            ROOT / "hardware/accelerator/build_hardware.tcl", "-tclargs", hw, "all"], hw, "build.log")
        boot.check_hardware(hw, instruction_port="M_AXI_IC")
        validate_extra(hw, True)
        receipt.write_text(json.dumps({"inputs": key(), "directory": hw.name}) + "\n")
        return
    hw = args.hardware.resolve() if args.hardware else OUT / json.loads(receipt.read_text())["directory"]
    workspace = OUT / ("vitis-" + hw.name)
    validate_extra(hw)
    generated = OUT / "firmware"
    generated.mkdir(exist_ok=True)
    write_header(generated / "boot_layout.h")
    if args.stage in ("platform", "firmware"):
        stage = "platform" if args.stage == "platform" else "apps"
        env = dict(os.environ, BOOT_WORKSPACE=str(workspace), BOOT_XSA=str(hw / "platform.xsa"),
            BOOT_GENERATED=str(generated), BOOT_VITIS_STAGE=stage, XILINX_VITIS_DATA_DIR=str(OUT / "vitis-data"))
        boot.launch([boot.tool("vitis"), "-s", ROOT / "firmware/scripts/build_boot_apps.py"], OUT, stage + ".log", env)
        if stage == "apps":
            for name in boot.NAMES:
                shutil.copyfile(workspace / name / "build" / (name + ".elf"), generated / (name + ".elf"))
        return
    bit, processor = boot.check_hardware(hw, instruction_port="M_AXI_IC")
    validate_extra(hw, True)
    platform = workspace / "nexys_a7_platform/export/nexys_a7_platform/hw/platform.xsa"
    if platform.read_bytes() != (hw / "platform.xsa").read_bytes():
        raise ValueError("BSP and accelerator hardware handoff differ")
    footprint = check_bram((generated / "fpga_bootloader.elf").read_bytes())
    (generated / "application.img").write_bytes(pack((generated / "ddr_firmware.elf").read_bytes()))
    boot.launch([boot.tool("updatemem"), "-meminfo", hw / "routed.mmi", "-data", generated / "fpga_bootloader.elf",
        "-bit", bit, "-proc", processor, "-out", generated / "boot.bit", "-force"], generated, "updatemem.log")
    record = {"hardware": str(hw.relative_to(ROOT)), "hardware_inputs": key(), "bram_bytes": footprint,
        "sha256": {name: boot.digest((generated / name).read_bytes()) for name in
            ("ddr_firmware.elf", "fpga_bootloader.elf", "boot.bit", "application.img")}}
    (generated / "release.json").write_text(json.dumps(record, indent=2) + "\n")
    receipt.write_text(json.dumps({"inputs": key(), "directory": hw.name}) + "\n")
    print("AI64 volatile release built; no board or flash programming performed")


if __name__ == "__main__":
    main()
