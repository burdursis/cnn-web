# Purpose: Add QSPI, boot status and the DDR instruction path while checking preserved DDR/PHY/reset/interrupt connections.
# Incremental edit of an open copy of the owner's DDR2 design.
set cpu [get_bd_cells microblaze_0]
set fabric [get_bd_cells microblaze_0_axi_periph]
proc same_net {source sink} {
    set a [get_bd_nets -of_objects $source]
    set b [get_bd_nets -of_objects [get_bd_pins $sink]]
    if {$a eq "" || $a ne $b} {error "Unexpected existing wiring at $sink"}
}
same_net [get_bd_ports reset_rtl_0] mig_7series_0/sys_rst
same_net [get_bd_pins mig_7series_0/ui_clk_sync_rst] rst_ddr/ext_reset_in
same_net [get_bd_pins rst_ddr/peripheral_aresetn] mig_7series_0/aresetn
same_net [get_bd_pins clk_wiz_1/locked] rst_clk_wiz_1_100M/dcm_locked
same_net [get_bd_pins axi_ethernetlite_0/ip2intc_irpt] microblaze_0_axi_intc/intr
if {[get_property CONFIG.NUM_MI $fabric] != 4 || [get_property CONFIG.NUM_SI $fabric] != 1} {
    error "Expected the saved four-slave DDR2 SmartConnect"
}

set_property CONFIG.C_I_AXI 1 $cpu
set_property -dict {CONFIG.NUM_MI 6 CONFIG.NUM_SI 2} $fabric
connect_bd_intf_net [get_bd_intf_pins microblaze_0/M_AXI_IP] [get_bd_intf_pins microblaze_0_axi_periph/S01_AXI]
assign_bd_address -target_address_space [get_bd_addr_spaces microblaze_0/Instruction] \
    -offset 0x80000000 -range 128M [get_bd_addr_segs mig_7series_0/memmap/memaddr]

set spi [create_bd_cell -type ip -vlnv xilinx.com:ip:axi_quad_spi:3.2 axi_quad_spi_0]
set_property -dict {CONFIG.C_SPI_MODE 0 CONFIG.C_USE_STARTUP 1 CONFIG.C_SCK_RATIO 16 CONFIG.C_FIFO_DEPTH 16 CONFIG.C_NUM_SS_BITS 1} $spi
set gpio [create_bd_cell -type ip -vlnv xilinx.com:ip:axi_gpio:2.0 boot_gpio]
set_property -dict {CONFIG.C_IS_DUAL 1 CONFIG.C_ALL_INPUTS 1 CONFIG.C_GPIO_WIDTH 1 CONFIG.C_ALL_INPUTS_2 1 CONFIG.C_GPIO2_WIDTH 32} $gpio
create_bd_cell -type module -reference boot_status boot_status_0
connect_bd_intf_net [get_bd_intf_pins microblaze_0_axi_periph/M04_AXI] [get_bd_intf_pins axi_quad_spi_0/AXI_LITE]
connect_bd_intf_net [get_bd_intf_pins microblaze_0_axi_periph/M05_AXI] [get_bd_intf_pins boot_gpio/S_AXI]
set data_space [get_bd_addr_spaces microblaze_0/Data]
assign_bd_address -target_address_space $data_space -offset 0x44A00000 -range 64K [get_bd_addr_segs axi_quad_spi_0/AXI_LITE/Reg]
assign_bd_address -target_address_space $data_space -offset 0x40000000 -range 64K [get_bd_addr_segs boot_gpio/S_AXI/Reg]
# Keep peripheral registers out of the instruction address space.
foreach segment {axi_quad_spi_0/AXI_LITE/Reg boot_gpio/S_AXI/Reg axi_uartlite_0/S_AXI/Reg axi_ethernetlite_0/S_AXI/Reg microblaze_0_axi_intc/S_AXI/Reg} {
    exclude_bd_addr_seg -target_address_space [get_bd_addr_spaces microblaze_0/Instruction] [get_bd_addr_segs $segment]
}
connect_bd_net [get_bd_pins clk_wiz_1/clk_out1] [get_bd_pins axi_quad_spi_0/s_axi_aclk] [get_bd_pins axi_quad_spi_0/ext_spi_clk] [get_bd_pins boot_gpio/s_axi_aclk] [get_bd_pins boot_status_0/clk]
connect_bd_net [get_bd_pins rst_clk_wiz_1_100M/peripheral_aresetn] [get_bd_pins axi_quad_spi_0/s_axi_aresetn] [get_bd_pins boot_gpio/s_axi_aresetn] [get_bd_pins boot_status_0/resetn]
connect_bd_net [get_bd_pins mig_7series_0/init_calib_complete] [get_bd_pins boot_status_0/mig_ready]
connect_bd_net [get_bd_pins boot_status_0/ready] [get_bd_pins boot_gpio/gpio_io_i]
connect_bd_net [get_bd_pins boot_status_0/milliseconds] [get_bd_pins boot_gpio/gpio2_io_i]

set port [create_bd_intf_port -mode Master -vlnv xilinx.com:interface:spi_rtl:1.0 flash]
connect_bd_intf_net $port [get_bd_intf_pins axi_quad_spi_0/SPI_0]
set high [create_bd_cell -type ip -vlnv xilinx.com:ip:xlconstant:1.1 flash_inactive]
set_property CONFIG.CONST_VAL 1 $high
foreach name {flash_wp_n flash_hold_n} {
    connect_bd_net [get_bd_pins flash_inactive/dout] [create_bd_port -dir O $name]
}
validate_bd_design
save_bd_design
