#!/usr/bin/env bash
# Purpose: Run the baseline physical-board acceptance sequence using existing build artifacts.
set -eu
root=$(cd -- "$(dirname -- "$0")/.." && pwd)
release=$(realpath "${BOOT_BUILD_DIR:-$root/build/boot}/current")
elf=$release/fpga_bootloader.elf
nm=${MB_NM:-${AMD_ROOT:+$AMD_ROOT/gnu/microblaze/lin/bin/}mb-nm}
xsdb=${XSDB:-xsdb}
if [[ $xsdb == xsdb && -n ${AMD_ROOT:-} ]]; then xsdb="$AMD_ROOT/Vivado/bin/xsdb"; fi
symbol() { "$nm" "$elf" | awk -v name="$1" '$3 == name {print "0x" $1; found=1} END {exit !found}'; }
decode=$(symbol image_decode)
failure=$(symbol fail)
copy=$(symbol image_copy)
stream=$(symbol stream)
transaction=$(symbol transaction)
clock=$(symbol milliseconds)
objdump=${MB_OBJDUMP:-${AMD_ROOT:+$AMD_ROOT/gnu/microblaze/lin/bin/}mb-objdump}
exec "$xsdb" "$root/firmware/scripts/boot/test_images.tcl" "$release/application.img" "$decode" "$failure" "$copy" "$stream" "$transaction" "$clock" "$objdump" "$elf"
