# Purpose: Shared paths and project helpers for reproducible Vivado scripts.
set repo_root [file normalize [file join [file dirname [info script]] ../..]]
set build_root [file join $repo_root build]
if {[info exists ::env(APP)] && $::env(APP) eq "axi_diag"} {
    set build_root [file join $build_root axi_diag]
}
set project_file [file join $build_root hardware artix7_cnn.xpr]
if {[version -short] ne "2025.2"} {
    error "This design requires Vivado 2025.2; found [version -short]. Review IP migration separately."
}
proc open_or_create_project {} {
    global project_file repo_root
    if {[file exists $project_file]} {
        open_project $project_file
    } else {
        source [file join $repo_root hardware scripts create_project.tcl]
    }
}
