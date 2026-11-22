# Platform specification

Generate, rather than version, the Vitis platform/BSP:

| Setting | Value |
| --- | --- |
| Platform | `nexys_a7_platform` |
| Hardware | `build/export/design_1_wrapper.xsa`, including bitstream |
| Processor | `microblaze_0` (MicroBlaze, little endian) |
| Domain | `standalone_microblaze_0` |
| OS | standalone |
| Compiler | GCC bundled with Vitis 2025.2 |
| BSP stdin/stdout | `axi_uartlite_0` |
| Application | `hello_microblaze` |

The original BSP selects this UART by default. Verify these defaults after
platform generation, especially if adding another UART. The existing firmware
uses `xil_printf` and `sleep` from the standalone/xiltimer support libraries.
All generated BSP sources, SDT files, drivers, hardware handoff and XPFM exports
belong under build/vitis/, not this directory. See docs/build.md for regeneration.
