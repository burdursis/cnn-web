# Purpose: Exercise loader rejection/recovery paths with prepared test images; restore the commissioned boot state afterward.
# Exercise the production parser on live flash reads. Only its BRAM header copy
# is changed by XSDB. Finish by running with the original flash bytes.
if {$argc != 9} {error "Invoke through tools/test_board.sh"}
lassign $argv image decode failure copy stream transaction milliseconds objdump elf
set f [open $image rb]
set header [read $f 48]
close $f
if {[string length $header] != 48} {error "short reference header"}
proc regval {reg} {
    if {![regexp {:\s*([0-9a-fA-F]+)} [rrd $reg] -> hex]} {error "Cannot read $reg"}
    return [expr 0x$hex]
}
proc until_pc {address} {
    # The loader runs from uncached writable BRAM. This MDM has no free
    # hardware instruction breakpoints. XSDB restores the instruction on removal.
    set breakpoint [bpadd -type sw -addr $address]
    try {
        con -block -timeout 20
        if {[regval pc] != $address} {error "Missed breakpoint at $address"}
    } finally {bpremove $breakpoint}
}
# I is big-endian in Tcl's binary format; explicitly serialize little-endian bytes.
proc le32 {value} {
    return [binary format c4 [list $value [expr {$value >> 8}] [expr {$value >> 16}] [expr {$value >> 24}]]]
}
set server TCP:127.0.0.1:3121
if {[info exists ::env(HW_SERVER_URL)]} {set server $::env(HW_SERVER_URL)}
connect -url $server
targets -set -filter {name =~ "MicroBlaze #0"} -timeout 10
try {
    foreach {case offset new code} {
        magic 0 0 1                 version 4 0 2
        size 8 0xffffffff 3         destination 12 0x40600000 4
        entry 16 0x80000002 5       header_crc 44 xor 6
        flags 32 1 7                payload_crc 28 xor 8
    } {
        rst -processor -stop
        until_pc $decode
        set buf [regval r5]
        if {$buf < 0x50 || $buf > 0x20000-48} {error "unexpected BRAM header address"}
        binary scan $header cu* expected
        set readbytes [mrd -value -size b $buf 48]
        if {[binary format c* $readbytes] ne $header} {error "flash header differs from release"}
        if {$new eq "xor"} {
            set damaged [string replace $header $offset $offset [binary format c [expr {1 ^ [lindex $expected $offset]}]]]
        } else {
            set damaged [string replace $header $offset [expr {$offset+3}] [le32 $new]]
        }
        if {$case ne "header_crc"} {
            set damaged [string replace $damaged 44 47 [le32 [zlib crc32 [string range $damaged 0 43]]]]
        }
        binary scan $damaged cu* bytes
        mwr -size b $buf $bytes
        until_pc $failure
        if {[regval r5] != $code} {error "unexpected $case error code: [rrd r5]"}
        puts "PASS $case error $code"
        con
        after 300
        stop
    }
    # Redirect just the calibration load to a known zero word in BRAM.
    # Resolve it in this release and verify the live GPIO pointer before injection.
    set listing [exec $objdump -d --disassemble=main $elf]
    set pattern {([[:xdigit:]]+):[^\n]*\mlwi\s+(r\d+), (r\d+), 0[ \t]*\n[^\n]*\mandi\s+\2, \2, 1\M}
    if {![regexp $pattern $listing -> pc value_reg base_reg]} {error "Cannot locate calibrated-status load"}
    rst -processor
    until_pc [expr 0x$pc]
    if {[regval $base_reg] != 0x40000000 || [mrd -value 0x18] != 0} {error "Unexpected GPIO base or BRAM scratch value"}
    rwr $base_reg 0x18
    until_pc $failure
    if {[regval r5] != 13} {error "DDR calibration timeout not detected: [rrd r5]"}
    puts "PASS DDR timeout error 13"
    con
    after 300
    stop

    # Drop the RX data just after starting a read, so the real 20 ms timer
    # and SPI error recovery run on the board.
    rst -processor
    until_pc $transaction
    until_pc $milliseconds
    mwr 0x44a00060 0x1e6
    mwr 0x44a00060 0x186
    until_pc $failure
    if {[regval r5] != 10} {error "SPI timeout not detected: [rrd r5]"}
    puts "PASS SPI timeout error 10"
    con
    after 300
    stop

    # Corrupt one DDR byte after copying and before the independent readback.
    rst -processor
    until_pc $copy
    foreach pass {check copy} {
        until_pc $stream
        set return_pc [expr {[regval r15] + 8}]
        until_pc $return_pc
    }
    set address 0x80000050
    mwr -size b $address [expr {[mrd -value -size b $address] ^ 1}]
    until_pc $failure
    if {[regval r5] != 9} {error "DDR corruption not detected: [rrd r5]"}
    puts "PASS DDR readback error 9"
    con
    after 300
    stop
} finally {
    catch {stop}
    rst -processor -stop
    con
    disconnect
}
