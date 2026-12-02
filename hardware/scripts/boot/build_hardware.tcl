# Purpose: Reconstruct, implement and export the baseline boot hardware with timing and memory-map evidence.
# Run in a fresh generated directory. The original saved BD is a portable input.
if {[version -short] ne "2025.2"} {error "Vivado 2025.2 required"}
set here [file dirname [file normalize [info script]]]
set root [file normalize [file join $here ../../..]]
set out [file normalize [lindex $argv 0]]
set jobs [lindex $argv 1]
if {![string is integer -strict $jobs] || $jobs < 1} {error "Expected a positive job count"}
create_project artix7_cnn $out -part xc7a100tcsg324-1
set_property target_language Verilog [current_project]
set_property mem.enable_memory_map_generation 1 [current_project]
set_property xpm_libraries {XPM_CDC XPM_FIFO XPM_MEMORY} [current_project]
add_files -norecurse [glob -directory [file join $root hardware rtl ethernet] *.v]
add_files -norecurse [file join $root hardware rtl boot_status.v]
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
source [file join $here add_boot_hardware.tcl]
set wrapper [make_wrapper -files [get_files $bd] -top]
add_files -norecurse $wrapper
set_property top design_1_wrapper [current_fileset]
foreach xdc {nexys_a7.xdc nexys_a7_boot.xdc} {
    add_files -fileset constrs_1 -norecurse [file join $root hardware constraints $xdc]
}
update_compile_order -fileset sources_1
generate_target all [get_files $bd]
# Export a bit-free hardware handoff so the BSP can build during implementation.
write_hw_platform -fixed -force -file [file join $out platform.xsa]
launch_runs impl_1 -to_step write_bitstream -jobs $jobs
wait_on_run impl_1
if {![string match "*write_bitstream Complete*" [get_property STATUS [get_runs impl_1]]]} {
    error "Implementation failed: [get_property STATUS [get_runs impl_1]]"
}
open_run impl_1
if {[llength [get_cells -hier -filter {REF_NAME == STARTUPE2}]] != 1} {error "Missing dedicated flash clock"}
report_timing_summary -report_unconstrained -file [file join $out timing.rpt]
report_drc -file [file join $out drc.rpt]
foreach type {max min} {
    set path [get_timing_paths -delay_type $type -max_paths 1]
    if {$path eq "" || [get_property SLACK $path] < 0} {error "Routed $type timing failed"}
}
write_mem_info -force [file join $out routed.mmi]
write_hw_platform -fixed -include_bit -force -file [file join $out routed.xsa]
close_project
