# Nexys A7-100T resident-model release

This package installs the complete MicroBlaze/DDR2/Ethernet/AI64/AITM demo.
The MCS contains FPGA configuration, BRAM bootloader and DDR firmware including
the offline web UI and pretrained parameters. ABI 0.2 prepares the model before
HTTP listens, so the first prediction reuses the resident weights.

## Requirements

- Digilent Nexys A7-100T, FPGA `xc7a100tcsg324-1`.
- Linux with Bash, `sha256sum`, and Vivado 2025.2 including Artix-7 support.
- USB programming cable and board power; Ethernet for the browser demo.
- Board flash matching the default S25FL128S geometry. An alternate supported
  geometry can be selected with `CFGMEM_PART` as documented in `board.tcl`.

## Verify and install

1. Verify the downloaded ZIP using its adjacent `.sha256` file, then extract it.
   Run the remaining commands inside the extracted version directory.
2. With the board powered off, select SPI Flash/QSPI on JP1. Connect the USB
   PROG/UART cable and Ethernet, then power the board.
3. Set `AMD_ROOT` to the directory containing `Vivado/`. In a separate terminal,
   start the hardware server using that installation:

   ```sh
   export AMD_ROOT=/path/to/2025.2
   "$AMD_ROOT/Vivado/bin/hw_server"
   ```

4. In the package terminal, set the same `AMD_ROOT` and program flash:

   ```sh
   export AMD_ROOT=/path/to/2025.2
   sha256sum -c SHA256SUMS
   bash program.sh program
   ```

   This writes QSPI and verifies the programmed data. Expect
   `FLASH PROGRAM COMPLETE`. Do not interrupt the write.
5. Optionally open the board UART at 115200 baud, 8N1, no flow control. Start the
   stored image with:

   ```sh
   bash program.sh boot
   ```

   Expect `FLASH AND DDR CRC OK`, `DDR2 TEST PASS`, `INFERENCE PREPARE OK`,
   `HTTP READY`, and `APPLICATION BOOT OK` on UART.
6. Put the PC's wired interface on the same subnet, for example
   `192.168.1.10/24`. Open **http://192.168.1.50**, select MNIST and predict a digit.
   Internet access is not needed for the UI or inference.

After installation the image persists across power loss. Disconnect active
Vivado Hardware Manager sessions before a power-cycle demonstration. The DONE
LED confirms FPGA configuration, while the UART and HTTP response confirm the
application started. Only one Digilent target may be connected unless
`HW_TARGET` is set explicitly. `HW_SERVER_URL` selects a non-default server.

## Contents

`nexys_a7.mcs` is the persistent programming image. `boot.bit` and
`ddr_firmware.elf` are matched development artifacts; downloading only an ELF
does not install the full system. `release.json` records original artifact
hashes; `version.json` identifies the source tag. `SHA256SUMS` covers the entire
package. Retain `LICENSE` and `NOTICES.txt` with any redistributed copy.
