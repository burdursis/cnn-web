#!/usr/bin/env python3
"""Simulate MAC/vector/local-tensor RTL and replay production model commands."""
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
# Generate the exact production scheduler's MMIO replay and golden trace first.
subprocess.run([sys.executable, ROOT / "tests/test_lenet_pipeline.py"], check=True)
import shutil
shutil.copyfile(out / "tensor-replay.txt", work / "tensor-replay.txt")
benches = [ROOT / ("tests/inference/" + name + ".sv") for name in
           ("tb_ai_tile", "tb_ai_ops", "tb_ai_tensor")]
commands = [[tool("xvlog"), "--sv", *sources, *benches]]
for top in ("tb_ai_tile", "tb_ai_ops", "tb_ai_tensor"):
    commands += [[tool("xelab"), top, "--timescale", "1ns/1ps", "-s", top + "_test"],
                 [tool("xsim"), top + "_test", "-runall"]]
for i, command in enumerate(commands):
    result = subprocess.run(list(map(str, command)), cwd=work, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    (work / f"step-{i}.log").write_text(result.stdout)
    if result.returncode:
        raise SystemExit(result.stdout[-5000:])
    if Path(str(command[0])).name == "xsim":
        marker = {"tb_ai_tile_test":"AI64 RTL PASS", "tb_ai_ops_test":"AIOP RTL PASS",
                  "tb_ai_tensor_test":"AITM RTL PASS"}[command[1]]
        if marker not in result.stdout or "Fatal:" in result.stdout:
            raise SystemExit(result.stdout[-5000:])
        print(result.stdout[result.stdout.index(marker):].splitlines()[0])
print(work)
