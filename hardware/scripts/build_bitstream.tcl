# Purpose: Run implementation for the standalone bring-up project and produce its configuration bitstream.
source [file join [file dirname [info script]] common.tcl]
open_or_create_project
set jobs 4
if {[info exists ::env(JOBS)]} {set jobs $::env(JOBS)}
if {![string is integer -strict $jobs] || $jobs < 1} {error "JOBS must be a positive integer"}
set bd [get_files design_1.bd]
generate_target all $bd
launch_runs synth_1 -jobs $jobs
wait_on_run synth_1
if {[get_property PROGRESS [get_runs synth_1]] ne "100%"} {
    error "Synthesis failed; inspect build/hardware/artix7_cnn.runs/synth_1/runme.log"
}
launch_runs impl_1 -to_step write_bitstream -jobs $jobs
wait_on_run impl_1
if {[get_property PROGRESS [get_runs impl_1]] ne "100%"} {
    error "Implementation failed; inspect build/hardware/artix7_cnn.runs/impl_1/runme.log"
}
open_run impl_1
file mkdir [file join $build_root reports]
report_timing_summary -report_unconstrained -file [file join $build_root reports timing_summary.rpt]
report_drc -file [file join $build_root reports drc.rpt]
report_utilization -file [file join $build_root reports utilization.rpt]
set setup_paths [get_timing_paths -delay_type max -max_paths 1]
set hold_paths [get_timing_paths -delay_type min -max_paths 1]
if {![llength $setup_paths] || ![llength $hold_paths]} {error "No timed paths found"}
if {[get_property SLACK $setup_paths] < 0 || [get_property SLACK $hold_paths] < 0} {
    error "Timing failed; see build/reports/timing_summary.rpt"
}
puts "BITSTREAM_VALIDATED"
close_project
