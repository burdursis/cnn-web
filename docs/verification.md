# Reconstruction verification

Performed on 2026-11-22, Europe/Istanbul, with the installed Linux Vivado
2025.2 build 6299465 and Vitis 2025.2 build 6295257. This report distinguishes
tool validation from the owner's earlier successful physical-board test.

Completed checks:

- Recreated the project from the repository Tcl and passed
  `validate_bd_design` without relying on an existing Vivado project or platform.
- Reviewed IP configuration, clock/reset wiring, pin constraints and address map
  during repository conversion.
- Recreated and validated a source-only copy in a directory containing a space.
- Checked required sources, configuration paths, source sizes and Git ignore
  rules. Exercised build-directory cleanup guards and missing-tool errors.
- Removed the temporary conversion copies, old workspaces and frozen comparison
  data after validation. They are not required to build this repository.

Synthesis, implementation and bitstream generation completed successfully in
the new build directory, using the default run strategies and no
external incremental synthesis checkpoint. The routed results are:

| Metric | Result |
| --- | --- |
| Worst setup slack | 1.667 ns |
| Total negative setup slack | 0.000 ns |
| Worst hold slack | 0.056 ns |
| Total negative hold slack | 0.000 ns |
| Worst pulse-width slack | 3.000 ns |
| Missing-clock endpoints | 0 |
| Unconstrained internal endpoints | 0 |

These measurements cover the supplied timing constraints. The original external
I/O limitations remain: two inputs without input delays (reset/UART RX) and one
output without an output delay (UART TX). No additional external timing model
was introduced during organization.

The routed DRC has the same two warning classes as the original:

- `CFGBVS-1`: configuration-bank CFGBVS/CONFIG_VOLTAGE properties are absent.
- `RTSTAT-10`: fifteen internal SmartConnect nets have no routable loads.

Neither warning was silently fixed; both require a separate hardware review if
changing the established design. There are no detected functional configuration
discrepancies. The only intentional build-policy change is removal of generated
incremental checkpoint and board-store dependencies. Bitstream binary identity
is not asserted.

The final `make firmware` end-to-end run completed successfully: Vivado hardware
build, bitstream-inclusive XSA export, new Vitis standalone platform, and
application compilation/link. The XSA ZIP CRC check passes and its included
bitstream is byte-identical to the final build's `.bit` file. The BSP's generated
stdin/stdout settings both select `axi_uartlite_0`.

The resulting ELF is ELF32, little endian, machine Xilinx MicroBlaze, entry point
`0x0`. `mb-size` reports 6,300 bytes text, 412 bytes data and 3,464 bytes BSS
(10,176 bytes total, including linker-reserved areas). The preserved startup and
counter strings are present. Both Vitis platform and application returned build
status 0. A subsequent `make hardware` correctly reused the validated build
without rerunning synthesis.

Program headers place the vectors at `0x0` and the remaining load region at
`0x50` with memory size `0x27A0`, within the 128 KiB BRAM.

Vitis's local gRPC server failed to start inside the restricted execution
sandbox (Netty server startup exception). The successful firmware build ran with
local-socket access outside that sandbox; outputs were directed to build/.
The firmware script now limits server startup to 90 seconds and reports an
actionable failure. This is an execution-environment limitation, not an FPGA
configuration discrepancy. Tool installers and normal tool runtime caches may
still follow vendor-specific host settings.

The installed `Vivado/bin/xsdb` launcher confirms Tcl-script support, and its
offline command help confirms the target filters, ambiguity errors, detection
timeout, processor reset and FPGA-programming options used in download.tcl.
The script selects `MicroBlaze #0` and allows ten seconds for target discovery.
The Vitis installation also has a Python XSDB API; it is not the executable for
this Tcl script. Actual device discovery and downloading remain unverified.

Remaining physical/manual checks: connect the Nexys A7, start hw_server, open
the serial terminal at 115200 8N1, run `make download`, and verify the startup
message and one-second counter. JTAG programming, UART capture, reset-button
behavior and the debug breakpoint sequence have not been exercised during this
repository conversion. No claim is made that the newly generated artifacts
were tested on the physical board. A repository-wide license selection remains
with the owner. Other OSes and tool versions remain untested.
