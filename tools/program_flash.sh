#!/usr/bin/env bash
# Purpose: Validate the selected immutable MCS before explicit program/verify operations; boot reloads the stored image.
set -eu
root=$(cd -- "$(dirname -- "$0")/.." && pwd)
out=${BOOT_BUILD_DIR:-"$root/build/boot"}
release=$(realpath "$out/current")
action=${1:-verify}
case "$action" in program|verify|boot) ;; *) echo 'Usage: program_flash.sh program|verify|boot' >&2; exit 2;; esac
vivado=${VIVADO:-vivado}
if [[ $vivado == vivado && -n ${AMD_ROOT:-} ]]; then vivado="$AMD_ROOT/Vivado/bin/vivado"; fi
if [[ $action != boot ]]; then
    python3 "$root/tools/flash_layout.py" --verify "$release/nexys_a7.mcs" "$release/configuration.bin" "$release/application.img"
fi
cd "$out"
exec "$vivado" -mode batch -nojournal -notrace -log "flash-$action.log" \
    -source "$root/hardware/scripts/boot/board.tcl" -tclargs "$action" "$release/nexys_a7.mcs" \
    "${CFGMEM_PART:-s25fl128sxxxxxx0-spi-x1_x2_x4}"
