# Purpose: Create the standalone Vivado project from version-controlled RTL, constraints and block-design inputs.
source [file join [file dirname [info script]] common.tcl]
if {[file exists $project_file]} {
    error "Project already exists. Use make project or make clean to regenerate it."
}
create_project artix7_cnn [file dirname $project_file] -part xc7a100tcsg324-1
set_property target_language Verilog [current_project]
set_property simulator_language Mixed [current_project]
set_property default_lib xil_defaultlib [current_project]
set_property enable_vhdl_2008 1 [current_project]
set_property use_inline_hdl_ip 1 [current_project]
set_property mem.enable_memory_map_generation 1 [current_project]
set_property xpm_libraries {XPM_CDC XPM_FIFO XPM_MEMORY} [current_project]
# The original project has no board_part and no custom IP repositories.
# Add future packaged IP under hardware/ip; do not add generated IP output here.
if {[llength [glob -nocomplain -directory [file join $repo_root hardware ip] */component.xml]]} {
    set_property ip_repo_paths [list [file join $repo_root hardware ip]] [current_project]
    update_ip_catalog
}
# Module references must resolve while the BD is being constructed.
set rtl_dir [file join $repo_root hardware rtl]
foreach file {mac_phy_link.v phy_mac_link.v util_mii_to_rmii.v eth_refclk_out.v eth_mdio_iobuf.v} {
    add_files -norecurse [file join $rtl_dir ethernet $file]
}
foreach pattern {*.v *.sv *.vhd *.vhdl} {
    foreach rtl [glob -nocomplain -directory $rtl_dir $pattern] {
        add_files -norecurse [list $rtl]
    }
}
update_compile_order -fileset sources_1
source [file join $repo_root hardware scripts create_block_design.tcl]
set result [cr_bd_design_1 ""]
if {$result ne "" && $result != 0} {error "Block design creation failed: $result"}
set bd [get_files design_1.bd]
open_bd_design $bd
validate_bd_design
save_bd_design
set wrapper [make_wrapper -files $bd -top]
add_files -norecurse [list $wrapper]
add_files -fileset constrs_1 -norecurse [list [file join $repo_root hardware constraints nexys_a7.xdc]]
set_property top design_1_wrapper [get_filesets sources_1]
set_property strategy {Vivado Synthesis Defaults} [get_runs synth_1]
set_property strategy {Vivado Implementation Defaults} [get_runs impl_1]
# Do not reuse the original generated incremental DCP.
set_property AUTO_INCREMENTAL_CHECKPOINT 0 [get_runs synth_1]
update_compile_order -fileset sources_1
puts "RECONSTRUCTION_VALIDATED: $project_file"
