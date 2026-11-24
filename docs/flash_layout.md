# Flash device and image layout

Digilent specifies 128 Mbit (16 MiB). Its Nexys A7-100T change notice lists S25FL128SAGMFx00 and S25FL127SABMFx00 starting at PCA D.2. Both support 24-bit standard READ (03h) and RDID (9Fh). The FL127S adds SFDP (5Ah). The two hybrid options use different numbers of 4 KiB parameter sectors and 64 KiB main sectors. Other FL-S orders have uniform 256 KiB sectors. Partition boundaries are multiples of 256 KiB. [Digilent change notice](https://files.digilent.com/resources/programmable-logic/documents/S25FL127S_PCN.pdf) · [Infineon FL127S data sheet](https://www.infineon.com/assets/row/public/documents/10/49/infineon-s25fl127s-128-mb-16-mb-3.0-v-spi-flash-memory-datasheet-en.pdf)

The board uses 3.3 V. DQ0 is K17, DQ1 is K18, DQ2/WP# is L14, DQ3/HOLD# is M14 and CS# is L13. E9 (CCLK_0) is the dedicated configuration clock, accessible after configuration through the AXI Quad SPI core's internal STARTUPE2. The XDC has no fabric SCK port. This implementation uses x1 for both configuration and software reads. It drives WP# and HOLD# high after configuration. The 100 MHz reference divided by 16 gives a 6.25 MHz software SCK, and CONFIGRATE is 3 MHz nominal. This mode works without changing the flash's nonvolatile quad-enable setting. [Digilent schematic](https://digilent.com/reference/_media/reference/programmable-logic/nexys-a7/nexys-a7-d2-sch.pdf) · [Digilent pin constraints](https://github.com/Digilent/digilent-xdc/blob/master/Nexys-A7-100T-Master.xdc) · [AMD PG153](https://docs.amd.com/r/en-US/pg153-axi-quad-spi/Enable-STARTUPE2-Primitive-Parameter)

| Byte interval (end excluded) | Use |
|---|---|
| 0x000000–0x400000 | FPGA configuration with BRAM loader |
| 0x400000–0xFC0000 | Application header and payload |
| 0xFC0000–0x1000000 | Reserved for future metadata or recovery |

UG470 gives 30,606,304 configuration bits for XC7A100T, or 3,825,788 bytes. The first partition rounds this up to the next power of two, 4 MiB. The build checks the actual configuration byte count from Vivado, the erase boundaries, application length, and physical capacity. It parses Intel HEX records and checks address coverage, checksums, contents and overlap against the SPI configuration binary and exact application bytes. The reserved region receives no data records. A valid image can contain up to 0xBC0000 minus 48 payload bytes. Flash programming is single-slot. Interrupted updates can require JTAG reprovisioning. [AMD UG470, table 1-1](https://docs.amd.com/v/u/en-US/ug470_7Series_Config)

Vivado 2025.2 uses `s25fl128sxxxxxx0-spi-x1_x2_x4` for the Digilent hybrid geometry (JEDEC 01 20 18, extension 4D 01). The installed AMD cfgmem table lists S25FL127S as a compatible part. The extension 4D 00 identifies uniform sectors, for which the explicit `CFGMEM_PART=s25fl128sxxxxxx1-spi-x1_x2_x4` selector is available. The loader reports the ID before interpreting the application. Hardware Manager also checks the part during programming.

## Version 1 format

All integers are serialized little-endian. CRC is CRC-32/ISO-HDLC, as implemented by Python `zlib.crc32`. The check value for ASCII `123456789` is 0xCBF43926.

| Offset | Bytes | Meaning |
|---|---:|---|
| 0 | 4 | ASCII N7BI |
| 4 | 2 | Version = 1 |
| 6 | 2 | Header size = 48 |
| 8 | 4 | Payload byte count |
| 12 | 4 | DDR destination = 0x80000000 |
| 16 | 4 | Aligned executable entry |
| 20 | 4 | Executable prefix length |
| 24 | 4 | Runtime memory span including NOBITS, heap and stack |
| 28 | 4 | CRC32 of the following payload |
| 32 | 4 | Flags, zero |
| 36 | 8 | Reserved, zero |
| 44 | 4 | CRC32 of header bytes 0 through 43 |

The linker emits an RX program segment starting with the DDR vector table and a data segment. The packer accepts static ELF32 little-endian MicroBlaze executables. Load and virtual addresses must agree. It rejects overlapping segments, dynamic linking, TLS, extra executable regions, and entries outside a complete instruction in the file-backed executable prefix. File-backed bytes and gaps form a flat payload, and trailing memory-only space is represented by its length. The fixed DDR base is part of the vector-forwarding ABI. Size checks use differences from exclusive limits so wraparound cannot admit BRAM, MMIO, or memory above the DDR aperture. CRC detects corruption. Images are not cryptographically signed.

```sh
python3 tools/image_pack.py build/boot/current/ddr_firmware.elf /tmp/application.img
python3 tools/flash_layout.py --verify build/boot/current/nexys_a7.mcs \
    build/boot/current/configuration.bin build/boot/current/application.img
```
