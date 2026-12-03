# Custom IP repositories

This directory contains no packaged custom IP. The platform uses the Vivado
2025.2 IP catalog, and the accelerator build additionally instantiates handwritten
`ai_tile_axi` and `ai_tensor_axi` RTL as block-design module references from
`../accelerator/rtl/`. Those modules do not require `component.xml` packages.

Future packaged IP can live in subdirectories here, each containing
`component.xml` and its required source/configuration files.
`create_project.tcl` enables this IP repository when such packages exist.
Generated IP products stay under `build/`.
