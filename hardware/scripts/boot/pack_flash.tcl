# Purpose: Combine loader-initialized configuration and application bytes at validated QSPI partition offsets.
if {[version -short] ne "2025.2"} {error "Vivado 2025.2 required"}
lassign $argv bit image offset megabytes out
set bit [file normalize $bit]
set image [file normalize $image]
set out [file normalize $out]
set config [list up 0 $bit]
write_cfgmem -force -format bin -size $megabytes -interface SPIx1 \
    -loadbit $config -file [file join $out configuration.bin]
write_cfgmem -force -format mcs -size $megabytes -interface SPIx1 \
    -loadbit $config -loaddata [list up $offset $image] -file [file join $out nexys_a7.mcs]
