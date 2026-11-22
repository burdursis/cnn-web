# Custom IP repositories

The current system uses the Vivado 2025.2 built-in IP catalog only. Future
packaged IP can live in subdirectories here, each containing `component.xml` and
its required source/configuration files. create_project.tcl enables this IP
repository when such packages exist. Generated IP products stay under build/.
