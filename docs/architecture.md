# Architecture and build boundaries

The current MNIST demo runs pretrained LeNet-5 on the Nexys A7-100T using a
generic 64-MAC array and an FPGA-resident tensor engine. MicroBlaze handles
Ethernet/HTTP, parameter transfers and graph scheduling. The RTL performs input
conversion, convolution/dense products, bias, quantization, ReLU, pooling and
argmax. Intermediate activations stay in two 4 KiB FPGA RAM slots. All model
weights remain in a separate 48 KiB RAM; biases fit in the tensor's 256-byte RAM.
Startup uploads parameters before HTTP listens; every normal request reuses them.

Read the [architecture/run guide](architecture_and_running.md) for deployment.

## Build targets

| Target family | Hardware/application | Source of truth |
|---|---|---|
| `make hardware`, `make firmware` | Original BRAM MicroBlaze UART counter | `hardware/scripts/create_block_design.tcl` |
| `make boot` | BRAM loader, DDR2, EthernetLite/RMII, QSPI, HTTP and tensor diagnostic; MNIST unavailable | `hardware/boot/base/design_1/design_1.bd` and `hardware/scripts/boot/add_boot_hardware.tcl` |
| `make accelerator-*` | Boot platform plus 4 KiB DDR instruction cache, AI64 MAC and AITM local tensors; MNIST available with matched firmware | `hardware/accelerator/build_hardware.tcl` |

The accelerator script copies and extends the boot block design in an isolated
build directory. Both accelerator peripherals run at 100 MHz and use AXI-Lite
PIO. AI64 occupies `0x44B00000..0x44B0FFFF`, and AITM occupies
`0x44B10000..0x44B1FFFF`, on the CPU data address space. Private ports connect
AITM gather to MAC A and MAC C to AITM affine. The data cache is disabled.

The implemented interface is ABI 0.2; see [resident model parameters](../hardware/accelerator/docs/resident_model.md).
The DMA/descriptor ABI 1.1 in
`hardware/accelerator/docs/architecture.md`, `register_map.md` and
`command_abi.md` is a future proposal. Accelerator completion is polled; there
is no accelerator DMA master or accelerator interrupt in the current build.

## Current inference data path

```mermaid
flowchart LR
    UI[Browser] -->|784 raw bytes via HTTP| MB[MicroBlaze and lwIP]
    MB -->|input and descriptors| TENSOR[AITM: local RAM and operators]
    MB -->|weights once, load and START commands| MAC[AI64: model RAM and 8x8 INT8 MAC array]
    TENSOR -->|private gather to A| MAC
    MAC -->|private registered C read| TENSOR
    TENSOR -->|class and ten signed logits| MB
    MB -->|JSON| UI
```

The CPU adapter supplies model-specific dimensions and addresses; neither RTL
core embeds LeNet weights or layer order. See [local tensors](../hardware/accelerator/docs/local_tensors.md)
for the activation path, [resident model](../hardware/accelerator/docs/resident_model.md)
for the current register additions and tests, and
[local-tensor acceptance](../hardware/accelerator/docs/local_tensors_acceptance.md)
for recorded pre-cache board results. Earlier MAC-only and AIOP offload reports preserve
their own historical measurements.

## Preserved UART baseline

The following diagram describes only the original UART target.
`create_block_design.tcl` was exported from an isolated copy of that working
Vivado project using `write_bd_tcl -no_project_wrapper` in Vivado 2025.2. The
reviewed project wrapper is maintained separately from that export.

```mermaid
flowchart LR
    OSC[100 MHz oscillator] --> CW[Clocking Wizard]
    CW -->|100 MHz| MB[MicroBlaze]
    CW -->|100 MHz| AXI[AXI SmartConnect]
    MB -->|instruction and data LMB| RAM[128 KiB dual-port local BRAM]
    MB -->|M_AXI_DP| AXI
    AXI --> UART[AXI UARTLite 115200]
    AXI --> INTC[AXI Interrupt Controller]
    INTC -->|interrupt interface| MB
    UART --> USB[USB UART]
    JTAG[JTAG] --> MDM[MicroBlaze Debug Module]
    MDM -->|debug| MB
    CW -->|locked| RESET[Processor System Reset]
    BUTTON[CPU reset button] --> RESET
    RESET --> MB
    RESET --> AXI
```

The diagram is conceptual; exact original reset wiring and unused interrupt
inputs are documented in [hardware](hardware.md). In this UART target the 50 MHz
output is unconnected. Its application uses polling output and `sleep(1)` and
performs no network initialization. The boot/accelerator variants add their own
Ethernet clocking, DDR and firmware.

## Source locations

| Location | Current contents |
| --- | --- |
| `hardware/rtl` | Ethernet MII/RMII/MDIO glue and boot status/timer |
| `hardware/accelerator/rtl` | MAC, local-tensor and shared numerical RTL; legacy vector regression core |
| `hardware/ip` | Reserved for packaged custom IP; current accelerator uses module references |
| `firmware/apps` | UART counter, BRAM bootloader and DDR HTTP/inference application |
| `firmware/platform` | Platform/domain policy; generated BSPs stay under `build/` |
| `tests/inference` | Host MMIO emulator and MAC/vector/local-tensor RTL benches |

Future extensions must budget BRAM, DDR/bus bandwidth, interrupt routing, PHY
I/O voltage and clock-domain crossings against the integrated implementation.
The 128 KiB processor BRAM, DDR/network buffers and accelerator activation RAM
serve distinct purposes; activation capacity is not the size of system DDR.
