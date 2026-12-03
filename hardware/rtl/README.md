# Custom RTL

The preserved UART-only target requires no handwritten RTL; Vivado generates
its top-level wrapper under `build/`. The boot and accelerator builds use:

| Source | Role |
|---|---|
| `boot_status.v` | Synchronizes DDR calibration readiness and counts milliseconds at 100 MHz |
| `ethernet/*.v` | EthernetLite MII/RMII conversion, PHY link, reference clock and MDIO glue |
| `../accelerator/rtl/*.sv`, `*.v` | Generic MAC/local-tensor cores and Vivado module-reference wrappers |

The boot/accelerator Tcl scripts add their sources explicitly. The original
`create_project.tcl` discovers only top-level HDL files here; subdirectories need
explicit source lists. See the [current architecture](../../docs/architecture.md).
