# Artix-7 CNN development platform

Start with the [architecture, source map and run guide](docs/architecture_and_running.md).
Code style is defined in `.clang-format`; generated weight/web sources are not edited manually.

Prebuilt board installers and verification checksums are in [releases](releases/README.md).

## Embedded HTTP and inference foundation

The DDR application now serves an offline drawing/upload UI at
`http://192.168.1.50`, a health/model REST API and binary tensor uploads using
lwIP RAW TCP. `make boot` includes this application in the existing QSPI image;
the original BRAM UART target and bootloader interfaces are preserved.

Pretrained Q1.7 LeNet-5 parameters are imported unchanged from a pinned
mjao1/cnn-fpga revision. Our generic 64-MAC INT8 tile now executes every
convolution/dense product. A reusable vector engine performs input conversion,
bias, floor shift, saturation, ReLU, pooling and signed argmax. Intermediate
activations remain in FPGA block RAM; a private port passes MAC results
directly into bias/ReLU. The [resident model](hardware/accelerator/docs/resident_model.md)
keeps all weights in 48 KiB of FPGA RAM and all biases in the tensor RAM.
MicroBlaze uploads them during startup before HTTP listens, then reuses them for
subsequent images and only supplies input/descriptors and schedules commands.
The API returns signed logits and the browser offers ten authentic
labeled MNIST presets. No model was trained or requantized.

Use the isolated **accelerator build** for MNIST:

```sh
make accelerator-hardware AMD_ROOT=/path/to/2025.2
make accelerator-platform AMD_ROOT=/path/to/2025.2
make accelerator-firmware AMD_ROOT=/path/to/2025.2
make accelerator-release AMD_ROOT=/path/to/2025.2
make accelerator-flash-image AMD_ROOT=/path/to/2025.2
```

The ABI 0.2 startup-resident model release is installed in QSPI and was verified
by direct flash reload, loader/DDR CRC, DDR test, model preparation and HTTP
startup. The matched image is `build/accelerator/current/nexys_a7.mcs`.
Rebuilding/packaging alone does not install a later image.
Use the explicit `accelerator-flash-program` target to install it; the preserved
`flash-program` target still belongs to the original boot build.

See [complete numerical offload](hardware/accelerator/docs/full_offload.md) and
[AI64 build, volatile deployment and verification](hardware/accelerator/docs/bringup.md).
The current implemented ABI 0.2 uses PIO with bounded 8x8x256 GEMM and resident
parameters; it requires rebuilding both hardware and firmware. The
[ABI 1.1 DMA architecture](hardware/accelerator/docs/architecture.md) is a later
proposal. New models reuse the tile through validated software lowering adapters.
The preserved `make boot` hardware has no tile and continues to report MNIST
unavailable; **Tensor integrity test** remains a separate CRC32/pixel-sum test.

The production C scheduler, with test-only emulation of both engines, matches all
6,070 supplied golden values and all 10,000 logits on the fixed 1,000-image
subset. That is host verification, not a hardware accuracy claim. Actual board
results and full latency are recorded separately by `tools/test_mnist_board.py`
and summarized in [full-offload acceptance](hardware/accelerator/docs/full_offload_acceptance.md).
The earlier [PIO optimization](hardware/accelerator/docs/pio_optimization.md)
reduced mean inference from 900 to 478 ms. The [FPGA-resident tensor profile](hardware/accelerator/docs/local_tensors_acceptance.md)
measured 228 ms on the same ordered 20-image board test, before resident weights.
The [startup-resident model](hardware/accelerator/docs/resident_model.md)
measured 105.45 ms mean inference on those same ordered 20 inputs, with zero
model uploads even in the first request. These short measurements
are separate from full-subset hardware accuracy.
See [asset inventory](models/mnist_lenet5/README.md),
[implementation plan](hardware/accelerator/docs/implementation_plan.md),
[HTTP instructions](docs/http_server.md) and [runtime](docs/inference_architecture.md).
The original [HTTP acceptance report](docs/acceptance_report.md) remains historical
baseline evidence. Run `make accelerator-test`, `make http-lwip-test`,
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
hardware/rtl/          Ethernet MII/RMII glue and boot status/timer RTL
hardware/accelerator/  MAC/local-tensor RTL, isolated build and interface docs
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

The [architecture overview](docs/architecture.md) distinguishes the preserved
UART/boot targets from the current accelerator build. EthernetLite/RMII, DDR
boot, HTTP, pretrained MNIST inference and all numerical operator offload are
implemented. Intermediate tensors remain in FPGA RAM. DMA, accelerator
interrupts and an autonomous graph loader remain future work.

The repository contains all inputs needed to rebuild the hardware and firmware.
The owner has not selected a repository-wide license; see [LICENSE](LICENSE).
