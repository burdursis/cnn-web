#!/usr/bin/env python3
"""Restore two missing Vitis Tcl-debugger entry points using sibling Vivado.

Default: inspect only. --stage prepares a repository-local test installation.
--install creates only absent entry points in the specified vendor installation.
Existing, different files are never overwritten. No XSCT project API is added.
"""
import argparse
import os
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
WRAPPER = '''#!/bin/sh
# Compatibility entry point for Vitis 2025.2 IDE's Tcl XSDB console.
# Use the actual Vivado launcher so it locates its own loader and libraries.
set -eu
toolchain_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
exec "$toolchain_root/Vivado/bin/xsdb" "$@"
'''
LINK = "../../Vivado/scripts/xsdb"


def check_inputs(toolchain):
    for name in ["Vitis/bin/vitis", "Vivado/bin/xsdb",
                 "Vivado/scripts/xsdb/xsdb/xsdb-server.tcl"]:
        if not (toolchain / name).is_file():
            raise RuntimeError(f"Required installed tool missing: {toolchain / name}")
    if toolchain.name != "2025.2":
        raise RuntimeError("This compatibility repair was verified only for release 2025.2")


def inspect_destinations(toolchain):
    wrapper = toolchain / "Vitis/bin/xsdb"
    scripts = toolchain / "Vitis/scripts/xsdb"
    for path in [wrapper, scripts]:
        if path.is_symlink() or path.exists():
            if path == wrapper and path.is_file() and path.read_text() == WRAPPER:
                print(f"Already installed: {path}")
            elif path == scripts and path.is_symlink() and os.readlink(path) == LINK:
                print(f"Already installed: {path} -> {LINK}")
            else:
                raise RuntimeError(f"Existing entry point is not this repair; refusing to change it: {path}")
        else:
            print(f"Missing: {path}")
    return wrapper, scripts


def install(toolchain):
    wrapper, scripts = inspect_destinations(toolchain)
    # Inspection of both paths precedes either modification.
    if not wrapper.exists():
        with wrapper.open("x") as output:
            output.write(WRAPPER)
        wrapper.chmod(0o755)
        print(f"Created launcher: {wrapper}")
    if not scripts.is_symlink():
        scripts.symlink_to(LINK, target_is_directory=True)
        print(f"Created script link: {scripts} -> {LINK}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--toolchain-root", type=Path, required=True,
                        help="Installation release directory containing Vitis/ and Vivado/")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--stage", action="store_true", help="Create a test tree only under build/")
    mode.add_argument("--install", action="store_true", help="Create the two absent vendor entry points")
    args = parser.parse_args()
    toolchain = args.toolchain_root.resolve()
    check_inputs(toolchain)
    if args.stage:
        build = ROOT / "build"
        if build.is_symlink():
            raise RuntimeError("Refusing symlinked build root")
        stage = build / "vitis-debug-compat/2025.2"
        if stage.exists() or stage.is_symlink():
            raise RuntimeError(f"Test tree already exists; inspect it before reusing: {stage}")
        (stage / "Vitis/bin").mkdir(parents=True)
        (stage / "Vitis/scripts").mkdir()
        (stage / "Vivado").symlink_to(toolchain / "Vivado", target_is_directory=True)
        install(stage)
        print(f"Test tree: {stage}")
    elif args.install:
        install(toolchain)
    else:
        inspect_destinations(toolchain)
        print("Inspection only; no files modified.")


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        sys.exit(1)
