# Purpose: Export the standalone hardware handoff consumed by firmware platform generation.
source [file join [file dirname [info script]] common.tcl]
if {![file exists $project_file]} {error "Run make hardware first"}
open_project $project_file
open_run impl_1
file mkdir [file join $build_root export]
write_hw_platform -fixed -include_bit -force -file [file join $build_root export design_1_wrapper.xsa]
close_project
