# Purpose: Program the standalone bring-up hardware and load its application through the selected JTAG target.
# Explicitly invoked by make download; connects to an already running hw_server.
if {$argc != 2} {error "Usage: Tcl XSDB download.tcl <bitstream> <elf>"}
lassign $argv bit elf
foreach path [list $bit $elf] {
    if {![file isfile $path]} {error "Missing artifact: $path"}
}
set url TCP:127.0.0.1:3121
if {[info exists ::env(HW_SERVER_URL)]} {set url $::env(HW_SERVER_URL)}
connect -url $url
# Fail if more than one matching device exists rather than choosing silently.
targets -set -filter {name =~ "xc7a100t*"} -timeout 10
fpga -file $bit
after 1000
# Select CPU #0; the MDM is a separate target in the debugger tree.
targets -set -filter {name =~ "MicroBlaze #0"} -timeout 10
rst -processor
after 1000
dow $elf
con
disconnect
