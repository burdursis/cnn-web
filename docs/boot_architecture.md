# Standalone boot on the Nexys A7-100T

Set the board's JP1 mode jumper to **SPI Flash / QSPI** before a cold start. The Artix-7 configuration engine reads address zero. The configured BRAM supplies the MicroBlaze reset vector, the loader reads the application from flash, and the application executes in DDR2. Normal operation requires board power. UART at 115200 8N1 is optional. JP2 selects USB versus SD in another configuration mode. [Digilent board manual](https://digilent.com/reference/_media/reference/programmable-logic/nexys-a7/nexys-a7_rm.pdf)

If the programming cable stays connected to a development PC, select **Disconnect Server** in any open Vivado Hardware Manager before switching board power. A cold start with an existing hardware session produced no UART or Ethernet response on this board. The next power cycle after disconnecting the server brought the network up automatically. The DONE LED indicates FPGA configuration completion. An ICMP reply from `192.168.1.50` verifies that the DDR application reached its network loop. [Board measurements](boot_test_plan.md)

## Rebuild and provision

Run from the repository root on Ubuntu with Python 3.9+, Make and the AMD 2025.2 tools. Vitis uses a local socket for its build server. Vivado Hardware Manager uses port 3121 by default.

```sh
export AMD_ROOT=/path/to/vivado/2025.2
make boot-test
make boot JOBS=6
make flash-program
make flash-boot
```

`make boot-hardware` runs synthesis, implementation, timing checks, DRC reporting and XSA/MMI export. `make boot` also creates a Vitis standalone platform and the two application components, packages the DDR ELF, invokes `updatemem`, and verifies the combined MCS. `make flash-program` erases and programs the file's occupied sectors and compares the result with the MCS. `make flash-verify` performs a separate comparison. Each flash-access command temporarily configures the FPGA with AMD's JTAG-to-SPI helper. Run `make flash-boot` afterwards to start the stored design. [AMD configuration memory programming](https://docs.amd.com/r/2025.2-English/ug835-vivado-tcl-commands/program_hw_cfgmem)

Outputs appear in `build/boot/current/`. The directory contains `boot.bit` with initialized BRAM, `fpga_bootloader.elf`, `ddr_firmware.elf`, `application.img`, `configuration.bin`, `nexys_a7.mcs`, build logs, and `release.json` with hashes. The manifest identifies the routed hardware directory containing `routed.xsa`, `routed.mmi`, `timing.rpt` and `drc.rpt`. Each Vitis workspace belongs to one release. A successful build switches `current` atomically. Hardware inputs are fingerprinted. The earlier GUI projects in `build/hardware` and `build/vitis` contain independently edited work. Use the `boot` targets for this design. The repository's historical `make clean` removes all of `build/`.

`AMD_ROOT` names the directory containing Vivado, Vitis and gnu. Sources from a configured AMD shell also work. `VIVADO`, `VITIS`, `UPDATEMEM`, `XSDB`, `MB_NM`, `BOOT_BUILD_DIR` and `JOBS` can be overridden. `HW_SERVER_URL` and `HW_TARGET` select a specific hardware server and cable for programming. The default requires exactly one Digilent target and one XC7A100T. See the [flash geometry and part selector](flash_layout.md).

## Hardware

The starting BD and the MIG customization under `hardware/boot/base/design_1/` come from the saved Vivado project. The tracked historical reconstruction lacked MIG. The build copies the saved BD and its MIG files into a generated project before applying `hardware/scripts/boot/add_boot_hardware.tcl`. EthernetLite's interrupt, MII/RMII bridge, DDR pins and timing parameters, clock wizard, and existing DDR AXI converter are carried forward.

| MicroBlaze address | Device or memory |
|---|---|
| 0x00000000–0x0001FFFF | Dual-port BRAM, instruction and data LMB |
| 0x40000000 | AXI GPIO channel 1, bit 0 = synchronized DDR calibration |
| 0x40000008 | AXI GPIO channel 2, 32-bit milliseconds since peripheral reset |
| 0x40600000 | UARTLite, 115200 baud |
| 0x40E00000 | EthernetLite, interrupt input 0 |
| 0x41200000 | AXI interrupt controller |
| 0x44A00000 | AXI Quad SPI, polled AXI4-Lite |
| 0x80000000–0x87FFFFFF | DDR2 through MIG, instruction and data AXI |

The saved hardware exposed DDR2 only on M_AXI_DP. Enabling M_AXI_IP and connecting it to a second slave input on the existing SmartConnect makes instruction fetch possible. Two additional master outputs serve SPI and GPIO at 100 MHz. The MIG UI domain still uses its AXI clock converter. The active-low board reset drives MIG sys_rst. MIG's ui_clk_sync_rst drives the DDR reset controller, whose peripheral reset releases MIG AXI and the converter's UI side. MicroBlaze reset depends on board reset and clock lock. A three-stage XPM synchronizer carries init_calib_complete into the CPU clock domain. The loader can print a five-second calibration timeout while executing entirely from BRAM.

The LAN8720A samples RMII TX on the board's forwarded 50 MHz clock. The existing forwarded clock is shifted +45 degrees. The final TXD and TXEN registers launch on the opposite edge of the unshifted bridge clock. The boot XDC checks the PHY's 4.0 ns setup and 1.5 ns hold plus 0.3 ns trace-skew allowance. Its RX path and the Ethernet interrupt wiring retain the saved design's connections. [Microchip LAN8720A data sheet](https://ww1.microchip.com/downloads/aemDocuments/documents/UNG/ProductDocuments/DataSheets/LAN8720A-LAN8720Ai-Data-Sheet-DS00002165.pdf)

## Loader and application

The BRAM ELF has a zero-byte heap, a 4 KiB stack and a 512-byte transfer buffer. The AMD standalone CRT establishes the stack and small-data anchors. The C loader masks interrupts at the CPU and interrupt controller. It disables configured caches before checking DDR through uncached accesses. The preserved `make boot` MicroBlaze has both caches disabled in hardware; the isolated [accelerator build](architecture_and_running.md) enables a 4 KiB DDR instruction cache and keeps the data cache disabled. SPI uses the AMD low-level register definitions, manual chip select, mode 0, eight-bit transfers and 16-byte FIFO batches. Every stalled receive batch has a 20 ms deadline. The first RDID transaction is discarded for STARTUPE2 clock acquisition. The second checks the family/density and extension. A read-only SFDP signature probe distinguishes the board's two documented FL-S options.

The loader checks the header and its CRC, reads the complete flash payload to validate CRC before writing DDR, checks a second pass while copying, and independently computes CRC from DDR. It zero-fills the trailing ELF memory size. A bad header, transfer or CRC routes to a BRAM recovery loop with a UART error code. A CPU reset retries the image. For a damaged FPGA configuration, the CPU cannot start. Reprogram the combined MCS through Hardware Manager in that case.

The loader arms three permanent BRAM exception/interrupt veneers and branches to the ELF entry with memory and instruction barriers. Each veneer preserves its scratch register and forwards to the corresponding slot at DDR base + 0x08, +0x10 or +0x20. The reset vector at zero always starts the BRAM loader. The DDR image includes its own CRT vectors and initialization, linked small-data areas, a 1 MiB heap and a 64 KiB stack. Initialized data arrives at its linked address. The CRT clears SBSS and BSS before entering C. The application checks initialized data and BSS, performs a 1,024-word read/write test in its own scratch buffer, initializes lwIP raw mode on EthernetLite with a static address, and prints `APPLICATION BOOT OK`. The millisecond counter drives lwIP timeouts. Ethernet interrupts are enabled by the AMD SDT adapter during initialization.

The error codes (printed in hexadecimal) are 01 magic, 02 version/header length, 03 size, 04 destination, 05 entry, 06 header CRC, 07 flags/reserved, 08 flash payload CRC, 09 DDR CRC, 0A SPI timeout, 0B SPI fault, 0C flash ID, 0D DDR timeout, 0E CPU trap before handoff, and 0F unexpected return. Application-detected startup errors print `APPLICATION ERROR` and halt. A hang after handoff requires external observation or a future watchdog.

AMD 2025.2 includes `data/embeddedsw/lib/sw_apps/srec_spi_bootloader`. It decodes ASCII S-records and their record checksums. This application uses one versioned binary image with whole-image CRC, explicit executable and runtime bounds, independent DDR readback and bounded SPI polling. The host performs ELF interpretation, keeping the reset-time parser small. The loader issues only flash identification and read commands.
