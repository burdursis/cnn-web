# Purpose: Legacy DDR connection helper for an open block design; check expected pins before modifying connectivity.

# connect_ddr.tcl
# Nexys A7 / MicroBlaze / MIG DDR2
# Run with design_1 Block Design open.

set BD_NAME design_1

set MIG mig_7series_0
set MB  microblaze_0

# Update these if actual clock pin names differ.
set SYS_CLK_PIN clk_wiz_1/clk_out1
set REF_CLK_PIN clk_wiz_1/clk_out4
set RESET_PORT reset_rtl_0

# -------------------------------
# Helpers
# -------------------------------
proc require_pin {name} {
    set p [get_bd_pins -quiet $name]
    if {[llength $p] == 0} {
        error "Missing BD pin: $name"
    }
    return $p
}

proc require_port {name} {
    set p [get_bd_ports -quiet $name]
    if {[llength $p] == 0} {
        error "Missing BD port: $name"
    }
    return $p
}

proc connect_if_free {source destination} {
    set dst [require_pin $destination]
    set existing [get_bd_nets -quiet -of_objects $dst]

    if {[llength $existing] == 0} {
        connect_bd_net $source $dst
        puts "Connected: $destination"
    } else {
        puts "Already connected: $destination"
    }
}

# -------------------------------
# Open Block Design
# -------------------------------
open_bd_design \
    [get_files ${BD_NAME}.bd]

current_bd_design $BD_NAME

# Validate dependencies before modifying BD.
require_pin $SYS_CLK_PIN
require_pin $REF_CLK_PIN
require_port $RESET_PORT

require_pin $MIG/ui_clk
require_pin $MIG/ui_clk_sync_rst
require_pin $MIG/aresetn
require_pin $MIG/init_calib_complete

set sys_clk_pin ""
foreach name [list \
    $MIG/sys_clk_i \
    $MIG/sys_clk] {
    if {[llength [get_bd_pins -quiet $name]] > 0} {
        set sys_clk_pin $name
        break
    }
}

if {$sys_clk_pin eq ""} {
    error "MIG system clock pin not found"
}

set ref_clk_pin ""
foreach name [list \
    $MIG/clk_ref_i \
    $MIG/clk_ref] {
    if {[llength [get_bd_pins -quiet $name]] > 0} {
        set ref_clk_pin $name
        break
    }
}

if {$ref_clk_pin eq ""} {
    error "MIG reference clock pin not found"
}

# -------------------------------
# Clock connections
# -------------------------------
connect_if_free \
    [require_pin $SYS_CLK_PIN] \
    $sys_clk_pin

connect_if_free \
    [require_pin $REF_CLK_PIN] \
    $ref_clk_pin

# -------------------------------
# MIG system reset (active low)
# -------------------------------
connect_if_free \
    [require_port $RESET_PORT] \
    $MIG/sys_rst

# -------------------------------
# DDR reset controller
# -------------------------------
if {[llength [get_bd_cells -quiet rst_ddr]] == 0} {
    create_bd_cell \
        -type ip \
        -vlnv xilinx.com:ip:proc_sys_reset:5.0 \
        rst_ddr
}

set_property \
    -dict [list CONFIG.C_EXT_RESET_HIGH {1}] \
    [get_bd_cells rst_ddr]

connect_if_free \
    [require_pin $MIG/ui_clk] \
    rst_ddr/slowest_sync_clk

connect_if_free \
    [require_pin $MIG/ui_clk_sync_rst] \
    rst_ddr/ext_reset_in

connect_if_free \
    [require_pin rst_ddr/peripheral_aresetn] \
    $MIG/aresetn

# -------------------------------
# AXI connection automation
# -------------------------------
set mig_axi [get_bd_intf_pins $MIG/S_AXI]

if {[llength [get_bd_intf_nets -quiet \
        -of_objects $mig_axi]] == 0} {

    apply_bd_automation \
        -rule xilinx.com:bd_rule:axi4 \
        -config [list \
            Master "/$MB/M_AXI_DP" \
            Clk_master "Auto" \
        ] \
        $mig_axi

    puts "AXI automation completed"
} else {
    puts "MIG S_AXI already connected"
}

# -------------------------------
# DDR2 external interface
# -------------------------------
set ddr_interface [get_bd_intf_pins -quiet $MIG/DDR2]

if {[llength $ddr_interface] > 0} {
    set extnet [get_bd_intf_nets -quiet \
        -of_objects $ddr_interface]

    if {[llength $extnet] == 0} {
        make_bd_intf_pins_external $ddr_interface
        puts "DDR2 external interface created"
    }
}

# -------------------------------
# AXI addresses
# -------------------------------
assign_bd_address

# -------------------------------
# Save and validate
# -------------------------------
save_bd_design
validate_bd_design
save_bd_design

puts "================================"
puts " DDR2 connection script finished"
puts "================================"
puts "Check MIG ui_clk and AXI clock crossing."
puts "Check init_calib_complete before RAM use."

