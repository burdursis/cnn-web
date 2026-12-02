# Artix-7 CNN development platform

## Embedded HTTP and inference foundation

The DDR application now serves an offline drawing/upload UI at
`http://192.168.1.50`, a health/model REST API and binary tensor uploads using
lwIP RAW TCP. `make boot` includes this application in the existing QSPI image;
the original BRAM UART target and bootloader interfaces are preserved.

Pretrained Q1.7 LeNet-5 weights and authentic MNIST examples are now imported and
audited from a pinned mjao1/cnn-fpga revision; see the
[64-MAC implementation plan](hardware/accelerator/docs/implementation_plan.md) and
[asset inventory/audit](models/mnist_lenet5/README.md). C/FPGA model execution is
the next milestone. The current MNIST endpoint reports unavailable; the separate
**Tensor integrity test** computes a real CRC32/pixel sum and never fabricates a
digit prediction. The runtime supports cooperative CPU backends and an explicit
unavailable FPGA backend. Accelerator work is a design proposal only.

See [HTTP build/API/UI instructions](docs/http_server.md),
[network validation](docs/network_validation.md),
[runtime and weight integration](docs/inference_architecture.md),
[acceptance evidence](docs/acceptance_report.md), and the
[accelerator proposal](hardware/accelerator/docs/architecture.md).
Run `make http-test`, `make http-lwip-test` (after building the BSP),
`make http-browser-test` and `make boot-test`.

## Standalone QSPI boot

The Nexys A7-100T boot target builds the BRAM loader, DDR2 lwIP firmware and a
combined 16 MiB flash programming image. Run `make boot` with `AMD_ROOT` set to
the Vivado/Vitis 2025.2 installation. The latest validated build is
`build/boot/current/nexys_a7.mcs`. See the [build and provisioning instructions](docs/boot_architecture.md),
[flash layout](docs/flash_layout.md), and [board test results](docs/boot_test_plan.md).
For a normal power-up, set JP1 to SPI Flash. If a development PC is attached,
disconnect any active Vivado Hardware Manager session. The DDR application
answers ping at `192.168.1.50`. New builds also include the HTTP application above.

## Earlier UART bring-up project

Reproducible source repository for the existing Nexys A7-100T MicroBlaze UART
system. This earlier BRAM application prints `MicroBlaze started!` followed by an
incrementing counter once per second. Use the DDR boot application for Ethernet
and the browser interface.

Target: Digilent Nexys A7-100T, **xc7a100tcsg324-1**. Required tools: **Vivado
2025.2 and Vitis 2025.2**, with Artix-7 device support and MicroBlaze tools.
The original design was tested on a physical board by its owner; see
[verification](docs/verification.md) for the reconstruction's measured results
and remaining board checks.

The processor, AXI fabric and UART run at 100 MHz. A dual-port 128 KiB BRAM
serves instruction/data LMB buses. SmartConnect connects the AXI interrupt
controller and UARTLite (115200 baud). MDM provides JTAG debugging. Clocking
Wizard also produces an unused 50 MHz clock. The original reset and interrupt
wiring is preserved; details are in [hardware](docs/hardware.md).

```text
hardware/rtl/          reserved for future custom RTL
hardware/constraints/  original Nexys A7 pin constraints
hardware/scripts/     project, block design, bitstream and XSA Tcl
hardware/ip/          reserved for future packaged custom IP
firmware/apps/hello_microblaze/src/  original C, CMake and linker inputs
firmware/platform/    platform/domain specification (generated BSP stays in build)
firmware/scripts/     Vitis Python build and XSDB download
tools/                build orchestration, Python standard library only
docs/                 architecture, hardware, build and verification notes
build/                all generated artifacts; ignored by Git
```

Install GNU Make and Python 3.9+ (the build helper uses `Path.is_relative_to`).
Source the appropriate tool's `settings64.sh`, or supply executable paths:

```sh
make hardware VIVADO=/path/to/2025.2/Vivado/bin/vivado JOBS=4
make xsa VIVADO=/path/to/2025.2/Vivado/bin/vivado
make firmware VIVADO=/path/to/2025.2/Vivado/bin/vivado VITIS=/path/to/2025.2/Vitis/bin/vitis
```

`make project` recreates and validates the project without synthesis. Hardware
inputs are fingerprinted; changed inputs trigger a fresh hardware build.
`make firmware` creates a fresh Vitis workspace, builds the standalone platform
and copies the resulting ELF to `build/firmware/hello_microblaze.elf`.
`make clean` deletes only this repository's `build/` directory.
Run targets sequentially; concurrent builds in the same checkout are unsupported.
Full steps and the GUI fallback are in [build instructions](docs/build.md).

Connect a powered board using its USB JTAG/UART port. Start `hw_server` from the
2025.2 installation in another terminal. Open the board's serial port at
**115200, 8 data bits, no parity, 1 stop bit, no flow control**, then run:

```sh
make download XSDB=/path/to/2025.2/Vivado/bin/xsdb
```

This explicitly programs the FPGA and downloads/runs the ELF. It does not program
configuration flash. UART should show:

```text
MicroBlaze started!
Counter: 0
Counter: 1
```

If output is absent, check the selected serial device, USB permissions and cable,
UART settings, power, and active-low CPU reset button. Use XSDB `connect`,
`targets`, select the MicroBlaze target, then `stop`, `rrd`, and `con` to inspect
or resume it. Do not let another debugger own the same cable. Check
`build/download.log` and the build logs for details.

The original roadmap in [architecture](docs/architecture.md) describes the early
UART baseline. EthernetLite/RMII, DDR boot and the HTTP/runtime foundation are
now implemented. Actual trained MNIST inference and an AXI accelerator remain
future work; see the current instructions and acceptance report above.

The repository contains all inputs needed to rebuild the hardware and firmware.
The owner has not selected a repository-wide license; see [LICENSE](LICENSE).
