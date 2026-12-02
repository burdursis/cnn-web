# Purpose: Replace only volatile DDR firmware after a valid boot handoff; disable stale instruction-cache state before download.
# Volatile DDR update of an already booted QSPI design. The running loader must
# already have enabled its BRAM-to-DDR vector veneers (normal APPLICATION BOOT OK).
# This preserves those veneers and all flash contents. Do not use on the old
# BRAM-only hello_microblaze design. Power-cycle returns to the stored firmware.
if {$argc != 1 || ![file isfile [lindex $argv 0]]} {error "Usage: xsdb download_http.tcl <ddr_firmware.elf>"}
set server TCP:127.0.0.1:3121
if {[info exists ::env(HW_SERVER_URL)]} {set server $::env(HW_SERVER_URL)}
connect -url $server
targets -set -filter {name =~ "MicroBlaze #0"} -timeout 10
if {[catch {stop} message] && $message ne "Already stopped"} {error $message}
if {([mrd -value 0x40000000] & 1) == 0} {
    con
    error "DDR is not calibrated; start the commissioned QSPI design first"
}
# Avoid peripheral IRQ entry while the DDR CRT/driver state is being replaced.
mwr 0x41200008 0
mwr 0x4120001c 0
# Clear interrupt/cache enables before replacing instructions. The new CRT/main
# invalidates and enables its configured instruction cache before serving HTTP.
rwr msr 0
dow -set-entry 1 [file normalize [lindex $argv 0]]
# Complete the reset-vector branch and first CRT register initialization under
# instruction stepping before full-speed resume. Verified on the local 2025.2
# MDM path; avoids resuming with a stale execution context after a live download.
# No processor reset is needed, so the loader's reset vector is left untouched.
stpi
stpi
puts [rrd pc]
con
puts "HTTP DDR firmware running; QSPI flash unchanged"
disconnect
