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
sources = sorted((ROOT / "hardware/accelerator/rtl").glob("*"))
benches = [ROOT / "tests/inference/tb_ai_tile.sv", ROOT / "tests/inference/tb_ai_ops.sv"]
commands = [[tool("xvlog"), "--sv", *sources, *benches]]
for top in ("tb_ai_tile", "tb_ai_ops"):
    commands += [[tool("xelab"), top, "--timescale", "1ns/1ps", "-s", top + "_test"],
                 [tool("xsim"), top + "_test", "-runall"]]
for i, command in enumerate(commands):
    result = subprocess.run(list(map(str, command)), cwd=work, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    (work / f"step-{i}.log").write_text(result.stdout)
    if result.returncode:
        raise SystemExit(result.stdout[-5000:])
    if Path(str(command[0])).name == "xsim":
        marker = "AI64 RTL PASS" if "tb_ai_tile" in command[1] else "AIOP RTL PASS"
        if marker not in result.stdout or "Fatal:" in result.stdout:
            raise SystemExit(result.stdout[-5000:])
        print(result.stdout[result.stdout.index(marker):].splitlines()[0])
print(work)
