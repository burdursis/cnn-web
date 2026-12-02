# Standalone boot acceptance

Use the same release for the MCS, symbol addresses and test image. The flash procedure writes the configuration and firmware sectors. The fault-injection procedure changes transient target state.

## Reproduce

1. Run `make boot-test`, then `make boot`. Read the BRAM footprint in `build/boot/current/release.json`. The routed XSA must match the bitstream and expose DDR on M_AXI_IP and M_AXI_DP.
2. Open the board's FTDI UART channel at 115200 8N1 with flow control disabled. Close other serial readers when capturing a boot log. Use `tools/uart_capture.py` for a timed capture.
3. Set JP1 to QSPI, program with `make flash-program`, and run an independent `make flash-verify`. Both load the temporary JTAG-to-SPI helper into the FPGA.
4. Start `make flash-boot` with a UART listener already open. The loader must print its banner, calibration status, JEDEC ID, header length, CRC/readback result and entry. The firmware must print `DDR2 TEST PASS`, its static IP and `APPLICATION BOOT OK`.
5. From a peer on the same Ethernet segment, run `ping -c 5 192.168.1.50` and `ip neigh show 192.168.1.50`. Confirm MAC `02:12:34:56:78:9a`. The board uses a fixed 100 Mb/s RMII bridge and a /24 netmask. Choose a LAN where this address is available. `xsdb firmware/scripts/boot/phy_status.tcl` reports PHY identity and link status.
6. With the release running, run `make boot-board-test`. XSDB lets the real loader read the flash header, substitutes malformed fields in its BRAM copy, and checks the error code at recovery. Further cases hold the sampled calibration flag low, drain the receive FIFO to trigger the SPI deadline, and flip a loaded DDR byte before independent readback. XSDB uses software breakpoints in uncached BRAM. The final processor reset starts a normal boot.
7. For a cold start, use **Disconnect Server** in any open Vivado Hardware Manager session. Switch board power off until DONE is dark, then switch power on with JP1 on SPI Flash. An attached serial port may passively capture bytes. A peer can verify the first ping and MAC with the programming cable disconnected when the board has independent power. Record the power operation and observed application/network result together.

Example passive capture with local tool paths configured:

```sh
python3 tools/uart_capture.py --device /dev/ttyUSBX --seconds 65 \
    --expect 'APPLICATION BOOT OK' -- make flash-boot
```

## Host coverage

The Python suite compiles the production C parser, CRC and chunk loader with a substitute flash reader. It checks the standard CRC vector, header checksum, version, fields, zero/oversized/overflowing lengths, DDR lower and upper bounds, alignment, entry in data, unsupported flags, payload corruption, interrupted reads, SPI errors and DDR readback corruption. A partially programmed payload with an erased tail must fail its CRC before the first DDR write. The success case spans multiple 512-byte transfers and preserves a guard after the runtime memory. ELF and Intel HEX tests cover malformed or truncated inputs, ranges, overlaps, checksum, missing records, reserved writes and byte order. An erased application header is also exercised.

## Physical acceptance on 24 November 2026

Evidence filenames below are relative to `build/boot/` in the original commissioning workspace. Each new build creates its own release directory.

The board was a Digilent Nexys A7-100T. Vivado/Vitis 2025.2 built release `release-uaruqzxb`. The combined MCS SHA-256 was `0b4f97d2b4dfd25bdbd1b50f416df8ac4aef2acad213c3e3ad6039f7345f728c`. The release manifest is `release-uaruqzxb/release.json`.

| Check | Observed result |
|---|---|
| Build and memory map | Implementation, XSA comparison, BRAM embedding and all five host tests passed. Loader footprint including stack was 10,160 of 131,072 bytes. Both instruction and data AXI mapped the full 128 MiB DDR aperture. `host-tests.log` |
| Flash device and geometry | RDID returned `01 20 18 4D 01 80` and the SFDP signature read returned four zero bytes, matching the documented S25FL128S hybrid geometry. `rdid.log` |
| Placement and integrity | The 3,825,788-byte configuration began at zero. The 48-byte header and 68,912-byte payload occupied `0x400000–0x410D5F` inclusive. Payload CRC32 was `4723D110`. The host checked every occupied byte of the combined MCS. `release-uaruqzxb/nexys_a7.prm` |
| Programming | Vivado erased, programmed and verified in 84 s. A second read-only flash comparison passed in 10 s. `flash-program.log` · `flash-verify.log` |
| Boot from stored image | The configuration engine asserted DONE after a reconfiguration request. The BRAM loader validated flash and DDR CRCs and entered `0x80000000`. The DDR application announced `APPLICATION BOOT OK`. `flash-boot.log` · `flash-boot-uart.log` |
| Ethernet and DDR | The app verified 1,024 DDR words, brought up the LAN8720A at 100 Mb/s and served ICMP at `192.168.1.50`. The host received five of five replies from MAC `02:12:34:56:78:9a`. The MDIO probe returned PHY ID `0007:C0F1` at address 1. `phy.log` · `flash-ping.log` |
| First physical power cycle | The operator switched board power off and back on with JP1 on QSPI. A passive UART capture recorded the entire sequence including `DDR2 TEST PASS` and `APPLICATION BOOT OK`. Ethernet disappeared and returned. A subsequent five-packet check passed. A read-only FPGA status query during the outage showed Master SPI mode and DONE low. No configuration, reset command or ELF download was issued. `cold-uart.log` · `cold-ping.log` · `cold-after.log` |
| Second power cycle, existing Vivado session connected | The board had answered the first 29 pings before power-off. After the switch cycle it produced no UART data or further replies during the rest of the five-minute capture. The host had an existing Vivado GUI connection to port 3121. The test issued no debug commands. `cold-passive-ping.log` |
| Third power cycle, Vivado disconnected | The operator selected **Disconnect Server** and power-cycled the board. The host observed zero active connections on port 3121. With no reset or download command, Ethernet replies resumed at 22:44:55 local time. Five further pings passed at an average of 3.035 ms with MAC `02:12:34:56:78:9a`. This application serves ICMP only after the DDR self-test and lwIP startup. The serial listener for this run opened after the network was already up. `isolated-cold-ping.log` · `isolated-confirm.log` · `isolated-debug-sockets.log` |

Before provisioning, the board also reported `BOOT ERROR 00000001 magic` for the missing application header. The live fault tests subsequently observed the following codes directly in the MicroBlaze argument register at the production loader's recovery entry. The simultaneous fault-run UART capture was partial. Each case used the same programmed image. `reset-many-uart.log` · `board-fault-results.log`

| Fault injected in volatile state | Recovery code in hex |
|---|---|
| Invalid magic, version or size | 01, 02, 03 |
| Destination in MMIO or unaligned entry | 04, 05 |
| Bad header CRC or unsupported flags | 06, 07 |
| Incorrect expected CRC for the actual flash payload | 08 |
| One DDR byte flipped between copying and readback | 09 |
| SPI RX FIFO cleared after a transfer started | 0A |
| Calibration input held low through the five-second deadline | 0D |

The routed design met its specified constraints with overall setup slack +1.017 ns, hold slack +0.015 ns and pulse-width slack +0.206 ns. The three RMII transmit outputs had +7.275 ns setup and +5.056 ns hold against the forwarded PHY clock. Vivado also lists 317 unconstrained internal endpoints, nine inputs without input delay and eight outputs in its missing-output-delay check. Its two DRC warnings concern a MIG PLL output buffer (REQP-1709) and nets with no routable loads (RTSTAT-10). `hardware-gfm3klwy/timing.rpt` · `hardware-gfm3klwy/drc.rpt`

Interrupted writes were exercised with erased and partially programmed images on the host. The physical flash programmer completed its write normally. Recovery from damage to the FPGA configuration requires reprovisioning through JTAG. The application reports detectable startup failures over UART. A software hang after handoff has no watchdog in this build.

### Version 1 header compatibility

After the loader adopted `struct boot_image_header`, all six host tests passed, including a check of every decoded field. Vitis 2025.2 built release `release-ewambqkc`. Loaded into FPGA SRAM on the same board, this loader read the previously programmed 68,912-byte application from QSPI, verified both CRCs, passed the DDR test and reached `APPLICATION BOOT OK`. All eleven on-board fault cases passed. The persistent flash still contains the commissioned release above. `release-ewambqkc/struct-sram-uart.log` · `release-ewambqkc/struct-board-faults.log`
