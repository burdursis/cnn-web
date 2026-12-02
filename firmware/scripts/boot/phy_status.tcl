# Purpose: Read PHY identity/link registers through the existing MDIO interface, then resume the processor.
# Read LAN8720A clause-22 registers over the existing EthernetLite MDIO port.
set server TCP:127.0.0.1:3121
if {[info exists ::env(HW_SERVER_URL)]} {set server $::env(HW_SERVER_URL)}
connect -url $server
targets -set -filter {name =~ "MicroBlaze #0"} -timeout 10
proc phy_read {phy reg} {
    mwr 0x40e007e4 [expr {0x400 | ($phy << 5) | $reg}]
    mwr 0x40e007f0 9
    for {set n 0} {$n < 100} {incr n} {
        if {([mrd -value 0x40e007f0] & 1) == 0} {
            set v [mrd -value 0x40e007ec]
            mwr 0x40e007f0 0
            return [expr {$v & 0xffff}]
        }
    }
    error "MDIO timeout"
}
stop
try {
    set found 0
    foreach phy {0 1} {
        set id1 [phy_read $phy 2]
        set id2 [phy_read $phy 3]
        if {$id1 == 0 || $id1 == 0xffff} {continue}
        phy_read $phy 1
        set bmsr [phy_read $phy 1]
        puts [format "PHY %d ID %04X:%04X BMSR %04X link=%d" $phy $id1 $id2 $bmsr [expr {($bmsr & 4) != 0}]]
        incr found
    }
    if {!$found} {error "PHY missing at LAN8720A strap addresses 0 and 1"}
} finally {
    con
    disconnect
}
