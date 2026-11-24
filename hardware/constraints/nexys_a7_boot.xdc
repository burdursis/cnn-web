# Digilent Nexys-A7-100T-Master.xdc, Quad SPI Flash. Dedicated CCLK uses STARTUPE2.
set_property -dict {PACKAGE_PIN K17 IOSTANDARD LVCMOS33} [get_ports flash_io0_io]
set_property -dict {PACKAGE_PIN K18 IOSTANDARD LVCMOS33} [get_ports flash_io1_io]
set_property -dict {PACKAGE_PIN L14 IOSTANDARD LVCMOS33} [get_ports flash_wp_n]
set_property -dict {PACKAGE_PIN M14 IOSTANDARD LVCMOS33} [get_ports flash_hold_n]
set_property -dict {PACKAGE_PIN L13 IOSTANDARD LVCMOS33} [get_ports {flash_ss_io[0]}]
set_property CFGBVS VCCO [current_design]
set_property CONFIG_VOLTAGE 3.3 [current_design]
set_property CONFIG_MODE SPIx1 [current_design]
set_property BITSTREAM.CONFIG.SPI_BUSWIDTH 1 [current_design]
set_property BITSTREAM.CONFIG.CONFIGRATE 3 [current_design]

# LAN8720A REF_CLK input mode, DS00002165 table 5-10. Allow 0.3 ns
# board skew beyond the PHY's 4.0 ns setup and 1.5 ns hold specification.
create_generated_clock -name eth_phy_ref -source [get_pins design_1_i/eth_refclk_out_0/inst/oddr_inst/C] -divide_by 1 [get_ports ETH_REFCLK]
set_output_delay -clock eth_phy_ref -max 4.3 [get_ports {ETH_TXD[*] ETH_TXEN}]
set_output_delay -clock eth_phy_ref -min -1.8 [get_ports {ETH_TXD[*] ETH_TXEN}]
