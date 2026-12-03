# Preserved hardware configuration

This document describes the original UART-only target built by `make hardware`.
The DDR/Ethernet boot extension and current MAC/local-tensor build are described
in the [architecture overview](architecture.md) and
[architecture/run guide](architecture_and_running.md).

Device `xc7a100tcsg324-1`, top `design_1_wrapper`, Block Design `design_1`.
The original project selects the part directly and has no `board_part`; rebuilding
does not require Digilent board-store files. The UART external interface is
`xilinx.com:interface:uart_rtl:1.0`. There are no custom IP repositories or
handwritten RTL sources in the baseline. The HDL wrapper is generated in build/.

| Block | Version | Preserved settings |
| --- | --- | --- |
| MicroBlaze | 11.0 | Debug, data AXI, instruction/data LMB enabled; template 8 |
| SmartConnect | 1.0 | One slave, two masters |
| AXI UARTLite | 2.0 | 115200 baud, 8-bit data, no parity |
| AXI Interrupt Controller | 4.1 | Fast interrupt support enabled |
| Inline concat | 1.0 | Existing two-input concat retained |
| MDM | 3.2 | Original MicroBlaze debug interface |
| Clocking Wizard | 6.0 | 100 MHz input, 100 MHz and 50 MHz outputs |
| Processor System Reset | 5.0 | External reset inferred active-low from port |
| LMB bus | 3.0 | Separate instruction and data buses |
| LMB BRAM controller | 4.0 | Two controllers, ECC disabled |
| Block Memory Generator | 8.4 | True dual-port RAM, BRAM controller mode |

`hardware/scripts/create_block_design.tcl` defines the IP configuration,
hierarchy, scalar/interface connectivity, external ports and address segments.
The concat uses inline HDL and therefore has no separate XCI.

| CPU address space | Address range | Target |
| --- | --- | --- |
| Data | `0x00000000–0x0001FFFF` | Data LMB BRAM controller |
| Instruction | `0x00000000–0x0001FFFF` | Instruction LMB BRAM controller |
| Data | `0x40600000–0x4060FFFF` | AXI UARTLite registers |
| Data | `0x41200000–0x4120FFFF` | AXI interrupt controller registers |

The two LMB windows access the same 128 KiB dual-port memory, not 256 KiB.
Firmware vectors occupy fixed low addresses; the general linker memory region
starts at `0x50`, length `0x1FFB0`, with a 1 KiB stack and 2 KiB heap.

`clk_100MHz` feeds Clocking Wizard. Its first output clocks the processor, LMB
controllers, SmartConnect, interrupt controller, UART and reset synchronizer.
The second output is enabled at 50 MHz but has no consumers. The Clocking Wizard
input definition generates the 10 ns timing constraint; the original XDC only
sets pin locations and I/O standards. No new constraints have been invented.

The active-low reset port drives `ext_reset_in`. Clocking Wizard `locked` drives
`dcm_locked`. MDM `Debug_SYS_Rst` drives both reset controller
`mb_debug_sys_rst` and Clocking Wizard `reset`. `mb_reset` drives CPU reset and
interrupt controller processor reset. `bus_struct_reset` drives local-memory
reset. `peripheral_aresetn` drives SmartConnect and peripheral AXI resets.

The concat output drives interrupt-controller `intr`; the controller's interrupt
interface connects to MicroBlaze. The concat inputs and UART interrupt output
are unconnected in the original design. This wiring is retained exactly; the
polling UART counter does not depend on peripheral interrupts. Future interrupt
users must review and connect the intended sources explicitly.

| External port | Package pin | I/O standard | Purpose |
| --- | --- | --- | --- |
| `clk_100MHz` | E3 | LVCMOS33 | Board oscillator |
| `reset_rtl_0` | C12 | LVCMOS33 | Active-low CPU reset button |
| `uart_rtl_0_rxd` | C4 | LVCMOS33 | FPGA UART RX |
| `uart_rtl_0_txd` | D4 | LVCMOS33 | FPGA UART TX |

`hardware/constraints/nexys_a7.xdc` is a byte-for-byte copy of the working XDC.
