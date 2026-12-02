# Purpose: Hardware Manager entry point. SRAM loading, flash programming, verification and reload are explicit separate actions.
# Hardware Manager operations for one Nexys A7. Only "program" enables flash writes.
if {[version -short] ne "2025.2"} {error "Vivado 2025.2 required"}
lassign $argv action file part
if {$action ni {sram boot program verify}} {error "Expected sram, boot, program or verify"}
if {$action ne "boot" && ![file isfile $file]} {error "Missing input file: $file"}
set server localhost:3121
if {[info exists ::env(HW_SERVER_URL)]} {set server $::env(HW_SERVER_URL)}
open_hw_manager
connect_hw_server -url $server
set pattern */Digilent/*
if {[info exists ::env(HW_TARGET)]} {set pattern $::env(HW_TARGET)}
set targets [get_hw_targets -quiet $pattern]
if {[llength $targets] != 1} {error "Select one connected Digilent cable with HW_TARGET. Found: $targets"}
open_hw_target [lindex $targets 0]
set devices [get_hw_devices -quiet -filter {PART == xc7a100t}]
if {[llength $devices] != 1} {error "Expected exactly one XC7A100T, found: $devices"}
set device [lindex $devices 0]
current_hw_device $device
refresh_hw_device -update_hw_probes false $device
if {$action eq "sram"} {
    set_property PROGRAM.FILE [file normalize $file] $device
    program_hw_devices $device
} elseif {$action eq "boot"} {
    boot_hw_device -timeout 45 $device
} else {
    if {$part ni {s25fl128sxxxxxx0-spi-x1_x2_x4 s25fl128sxxxxxx1-spi-x1_x2_x4}} {
        error "Select the FL-S cfgmem geometry matching the board"
    }
    set parts [get_cfgmem_parts -of_objects $device $part]
    if {[llength $parts] != 1} {error "Unexpected configuration-memory match: $parts"}
    set memory [create_hw_cfgmem -hw_device $device [lindex $parts 0]]
    set_property PROGRAM.ADDRESS_RANGE use_file $memory
    set_property PROGRAM.FILES [list [file normalize $file]] $memory
    set_property PROGRAM.UNUSED_PIN_TERMINATION pull-none $memory
    set_property PROGRAM.BLANK_CHECK 0 $memory
    set_property PROGRAM.ERASE [expr {$action eq "program"}] $memory
    set_property PROGRAM.CFG_PROGRAM [expr {$action eq "program"}] $memory
    set_property PROGRAM.CHECKSUM 0 $memory
    set_property PROGRAM.VERIFY 1 $memory
    create_hw_bitstream -hw_device $device [get_property PROGRAM.HW_CFGMEM_BITFILE $device]
    program_hw_devices $device
    refresh_hw_device -update_hw_probes false $device
    program_hw_cfgmem -hw_cfgmem $memory
    puts "FLASH [string toupper $action] COMPLETE"
}
close_hw_target
disconnect_hw_server
close_hw_manager
