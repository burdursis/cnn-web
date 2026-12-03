#!/usr/bin/env bash
# Standalone release installer: no source checkout or Vitis workspace required.
set -eu
release_dir=$(cd -- "$(dirname -- "$0")" && pwd)
action=${1:-verify}
case "$action" in
    program|verify|boot) ;;
    *) echo 'Usage: bash program.sh program|verify|boot' >&2; exit 2 ;;
esac
vivado=${VIVADO:-vivado}
if [[ $vivado == vivado && -n ${AMD_ROOT:-} ]]; then
    vivado="$AMD_ROOT/Vivado/bin/vivado"
fi
cd "$release_dir"
sha256sum -c SHA256SUMS
exec "$vivado" -mode batch -nojournal -notrace -log "flash-$action.log" \
    -source "$release_dir/board.tcl" -tclargs "$action" "$release_dir/nexys_a7.mcs" \
    "${CFGMEM_PART:-s25fl128sxxxxxx0-spi-x1_x2_x4}"
