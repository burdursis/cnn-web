# Existing architecture and integration boundaries

The supported baseline is a bare-metal MicroBlaze UART demonstration, not a CNN
or networked system. `create_block_design.tcl` is the source of truth for IP
instantiation and connections. It was exported from an isolated copy of the
working Vivado project using `write_bd_tcl -no_project_wrapper` in Vivado 2025.2.
The reviewed project wrapper is maintained separately from that export.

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

The diagram is conceptual; the exact original reset wiring and unused interrupt
inputs are documented in hardware.md. The 50 MHz Clocking Wizard output is
configured but unconnected. The application uses polling output and `sleep(1)`;
it installs no interrupt handler and performs no network initialization.

Future integration locations:

| Location | Intended use | Current contents |
| --- | --- | --- |
| `hardware/rtl` | MII/RMII glue, accelerator RTL | No custom RTL |
| `hardware/ip` | Packaged custom AXI IP | No custom IP |
| `firmware/apps` | Additional bare-metal applications | UART counter application |
| `firmware/platform` | Domain/BSP policy and documentation | Specification only |

Future Ethernet and CNN additions must explicitly budget the current 128 KiB
local memory, bus bandwidth, interrupt routing, PHY I/O voltage and clock-domain
crossings. Do not infer Ethernet support from the unused 50 MHz clock. Keep
source changes and validation reports reviewable as each feature is introduced.
