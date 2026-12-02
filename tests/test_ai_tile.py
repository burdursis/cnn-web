#!/usr/bin/env python3
"""Simulate the production AXI/64-MAC RTL using Vivado's bundled simulator."""
import os
import argparse
from pathlib import Path
import subprocess
import tempfile
import sys
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from boot_build import tool

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--amd-root", type=Path)
args = parser.parse_args()
if args.amd_root: os.environ["AMD_ROOT"] = str(args.amd_root)

out = ROOT / "build/accelerator"
out.mkdir(parents=True, exist_ok=True)
work = Path(tempfile.mkdtemp(prefix="rtl-test-", dir=out))
commands = [
    [tool("xvlog"), "--sv", ROOT / "hardware/accelerator/rtl/ai_tile_core.sv",
        ROOT / "hardware/accelerator/rtl/ai_tile_axi.v", ROOT / "tests/inference/tb_ai_tile.sv"],
    [tool("xelab"), "tb_ai_tile", "--timescale", "1ns/1ps", "-s", "ai_tile_test"],
    [tool("xsim"), "ai_tile_test", "-runall"],
]
for i, command in enumerate(commands):
    result = subprocess.run(list(map(str, command)), cwd=work, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    (work / f"step-{i}.log").write_text(result.stdout)
    if result.returncode:
        raise SystemExit(result.stdout[-5000:])
    if i == 2:
        if "AI64 RTL PASS" not in result.stdout or "Fatal:" in result.stdout:
            raise SystemExit(result.stdout[-5000:])
        print(result.stdout[result.stdout.index("AI64 RTL PASS"):].splitlines()[0])
print(work)
