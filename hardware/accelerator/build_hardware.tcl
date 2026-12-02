# Purpose: Extend a copy of the preserved boot design with cached instruction fetch and the generic AI64 peripheral; require routed timing to pass.
# Isolated extension of the preserved boot BD. No PHY/DDR/clock changes.
if {[version -short] ne "2025.2"} {error "Vivado 2025.2 required"}
set root [file normalize [file join [file dirname [info script]] ../..]]
set out [file normalize [lindex $argv 0]]
set mode [lindex $argv 1]
create_project artix7_cnn $out -part xc7a100tcsg324-1
set_property target_language Verilog [current_project]
set_property mem.enable_memory_map_generation 1 [current_project]
set_property xpm_libraries {XPM_CDC XPM_FIFO XPM_MEMORY} [current_project]
add_files -norecurse [glob -directory [file join $root hardware rtl ethernet] *.v]
add_files -norecurse [file join $root hardware rtl boot_status.v]
add_files -norecurse [file join $root hardware accelerator rtl ai_tile_core.sv]
add_files -norecurse [file join $root hardware accelerator rtl ai_tile_axi.v]
add_files -norecurse [file join $root hardware accelerator rtl ai_numeric_pkg.sv]
add_files -norecurse [file join $root hardware accelerator rtl ai_ops_core.sv]
add_files -norecurse [file join $root hardware accelerator rtl ai_tensor_core.sv]
add_files -norecurse [file join $root hardware accelerator rtl ai_tensor_axi.v]
add_files -norecurse [file join $root hardware accelerator rtl ai_ops_axi.v]
set dest [file join $out artix7_cnn.srcs sources_1 bd]
file mkdir $dest
file copy [file join $root hardware boot base design_1] $dest
set bd [file join $dest design_1 design_1.bd]
set mig_dir [file join $dest design_1 ip design_1_mig_7series_0_0]
add_files -norecurse [file join $mig_dir mig_a.prj]
add_files -norecurse $bd
set previous [pwd]
cd $mig_dir
open_bd_design $bd
cd $previous
source [file join $root hardware scripts boot add_boot_hardware.tcl]
set fabric [get_bd_cells microblaze_0_axi_periph]
# Cache only DDR instructions. Data/peripheral accesses remain uncached, so the
# existing Ethernet buffers, PIO registers and boot/vector handoff keep their ABI.
set_property -dict {CONFIG.C_USE_ICACHE 1 CONFIG.C_CACHE_BYTE_SIZE 4096 CONFIG.C_ICACHE_BASEADDR 0x80000000 CONFIG.C_ICACHE_HIGHADDR 0x87ffffff} [get_bd_cells microblaze_0]
set_property -dict {CONFIG.NUM_MI 8 CONFIG.NUM_SI 3} $fabric
connect_bd_intf_net [get_bd_intf_pins microblaze_0/M_AXI_IC] [get_bd_intf_pins microblaze_0_axi_periph/S02_AXI]
create_bd_cell -type module -reference ai_tile_axi ai_tile_0
connect_bd_intf_net [get_bd_intf_pins microblaze_0_axi_periph/M06_AXI] [get_bd_intf_pins ai_tile_0/S_AXI]
connect_bd_net [get_bd_pins clk_wiz_1/clk_out1] [get_bd_pins ai_tile_0/clk]
connect_bd_net [get_bd_pins rst_clk_wiz_1_100M/peripheral_aresetn] [get_bd_pins ai_tile_0/resetn]
set segments [get_bd_addr_segs ai_tile_0/S_AXI/*]
if {[llength $segments] != 1} {error "Unexpected accelerator segments: $segments"}
assign_bd_address -target_address_space [get_bd_addr_spaces microblaze_0/Data] -offset 0x44B00000 -range 64K $segments
exclude_bd_addr_seg -target_address_space [get_bd_addr_spaces microblaze_0/Instruction] $segments
# Generic vector operators complete the numerical pipeline without a CPU
# epilogue. They share the existing clock/reset and remain data-only peripherals.
create_bd_cell -type module -reference ai_tensor_axi ai_ops_0
connect_bd_intf_net [get_bd_intf_pins microblaze_0_axi_periph/M07_AXI] [get_bd_intf_pins ai_ops_0/S_AXI]
connect_bd_net [get_bd_pins clk_wiz_1/clk_out1] [get_bd_pins ai_ops_0/clk]
connect_bd_net [get_bd_pins rst_clk_wiz_1_100M/peripheral_aresetn] [get_bd_pins ai_ops_0/resetn]
foreach pin {local_lock local_a_we local_a_addr local_a_data local_a_strobe local_c_index local_c_data local_busy local_done local_m local_n local_k} {
    connect_bd_net [get_bd_pins ai_tile_0/$pin] [get_bd_pins ai_ops_0/$pin]
}
set op_segments [get_bd_addr_segs ai_ops_0/S_AXI/*]
if {[llength $op_segments] != 1} {error "Unexpected operator segments: $op_segments"}
assign_bd_address -target_address_space [get_bd_addr_spaces microblaze_0/Data] -offset 0x44B10000 -range 64K $op_segments
exclude_bd_addr_seg -target_address_space [get_bd_addr_spaces microblaze_0/Instruction] $op_segments
assign_bd_address -target_address_space [get_bd_addr_spaces microblaze_0/Instruction] -offset 0x80000000 -range 128M [get_bd_addr_segs mig_7series_0/memmap/memaddr]
validate_bd_design
save_bd_design
set wrapper [make_wrapper -files [get_files $bd] -top]
add_files -norecurse $wrapper
set_property top design_1_wrapper [current_fileset]
foreach xdc {nexys_a7.xdc nexys_a7_boot.xdc} {add_files -fileset constrs_1 -norecurse [file join $root hardware constraints $xdc]}
update_compile_order -fileset sources_1
generate_target all [get_files $bd]
write_hw_platform -fixed -force -file [file join $out platform.xsa]
if {$mode eq "project"} {close_project; exit}
launch_runs impl_1 -to_step write_bitstream -jobs 4
wait_on_run impl_1
if {![string match "*write_bitstream Complete*" [get_property STATUS [get_runs impl_1]]]} {error "Implementation failed"}
open_run impl_1
report_timing_summary -report_unconstrained -file [file join $out timing.rpt]
report_utilization -file [file join $out utilization.rpt]
report_drc -file [file join $out drc.rpt]
foreach type {max min} {
    set path [get_timing_paths -delay_type $type -max_paths 1]
    if {$path eq "" || [get_property SLACK $path] < 0} {error "Routed $type timing failed"}
}
write_mem_info -force [file join $out routed.mmi]
write_hw_platform -fixed -include_bit -force -file [file join $out routed.xsa]
close_project
