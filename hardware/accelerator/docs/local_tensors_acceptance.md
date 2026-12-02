# Local-tensor FPGA acceptance

Measured 3 December 2026 (local date), using the pinned pretrained model unchanged.
The [local-tensor architecture](local_tensors.md) replaces CPU activation copies
with two FPGA RAM slots, a private gather-to-MAC-A port and direct MAC-C-to-affine
read port. MicroBlaze uploads weights/descriptors and schedules generic commands.
No training, FC rescaling or quantization changes were made.

## Numerical and protocol verification

- Optimized production C scheduling with test-only mathematical MMIO passes
  ASan/UBSan: all 6,070 supplied golden values and all 10,000 fixed-subset logits.
  Host accuracy is 982/1,000, not physical FPGA accuracy.
- Integrated production RTL replay passes 21,232 bus/verification records,
  including all golden intermediate bytes. The signed MAC, shared numerical
  functions, local gather, direct affine, pooling and argmax execute in RTL.
- RTL tests cover negative pooling, signed argmax/ties, invalid descriptors,
  out-of-bounds gather, partial writes, AXI split/backpressure, busy rejection,
  abort and reuse. Existing MAC/vector tests pass as well.
- Per inference, the scheduler test asserts 196 raw-input word writes and only
  three final-logit word reads. There are zero CPU MAC-A writes and MAC-C reads.
  Weights remain PIO uploads (11,060 packed words); there is no DMA.
- Sanitized HTTP/runtime tests and the matched BSP's actual lwIP core pass.
- Physical HTTP tests pass model availability, assets, malformed input, exact
  binary CRC/sum, 100 repeats, half-close, partial uploads and concurrent jobs.

## Routed implementation

| Result | Measured |
|---|---:|
| Setup slack | +0.376 ns |
| Hold slack | +0.027 ns |
| Pulse-width slack | +0.206 ns |
| Slice LUTs | 32,696 / 63,400 |
| Slice registers | 56,252 / 126,800 |
| BRAM36 equivalents | 40 / 135 |
| Activation RAM | 8 KiB, four RAMB18 blocks |
| DSP48E1 | 68 / 240, including 64 MAC lanes |

The original DDR/Ethernet/boot map, pins, resets, interrupt routing and clocks
remain preserved. The data cache remains disabled and the 4 KiB DDR instruction
cache remains enabled. Inherited timing-coverage limits remain 193 no-clock pins
and 317 unconstrained internal endpoints. Slacks apply to constrained paths.

## Physical performance and accuracy scope

The same ordered 20 authentic inputs (two/class) used for the prior optimized
PIO release were tested with concurrent health traffic. Raw-input, label and
reference hashes match between the reports. All 200 output logits match the
pinned reference and all 20 predictions are correct.

| Metric | Earlier optimized PIO | FPGA-resident tensors |
|---|---:|---:|
| Mean on-board inference | 478.05 ms | 227.95 ms |
| Median / p95 / maximum inference | 470.50 / 501.95 / 520.00 ms | 230.00 / 235.00 / 235.00 ms |
| Mean HTTP wall time | 545.78 ms | 283.28 ms |
| Sequential throughput with health traffic | 1.832 images/s | 3.523 images/s |
| Health requests / socket errors | 59 / 0 | 27 / 0 |
| Maximum observed health response | 330.52 ms | 1,018.54 ms |

Mean inference is **52.32% shorter (2.10x)** in these short tests. They do not
establish sustained throughput or improved worst-case network latency. All
health requests completed, but the maximum response was higher in this run;
no improved network tail-latency guarantee is claimed.

Hardware counters report 9,644 MAC cycles plus 172,322 tensor cycles = 181,966
cycles, **1,819.66 us at 100 MHz**. This includes the internal RAM/gather work
that replaced CPU transfers. Counter coverage is therefore broader than the
older 168.67 us numerical-only total. The browser reports the actual sum and
measures end-to-end request time separately. Core time remains constant for the
fixed graph without value-dependent skipping.

A full 1,000-image physical run was not executed for this release. The host's
982/1,000 result is not claimed as FPGA accuracy; 20/20 does not establish that
rate. Full 10,000-image accuracy is likewise unclaimed.

## Browser and persistent installation

Actual Chromium passed real drawing, ten authentic presets, native 28x28 PNG
upload, exact logits, hardware classification and timing displays at desktop/
mobile sizes. The matched bitstream, loader and DDR application were packaged
into one immutable MCS, verified against their source bytes, then programmed
and verified on QSPI. The earlier optimized PIO package is retained locally for
rollback. `build/accelerator/current/` selects the new immutable release.

| Installed artifact | SHA-256 |
|---|---|
| nexys_a7.mcs | `d9ee4471e38de372179f91ab2caeffe717a685fad82dff681896312425117823` |
| boot.bit | `94a7b60d68a62f5dd6275e5341b4f89f9ec4cf6b7c6db229719bfe2fdff6a330` |
| fpga_bootloader.elf | `62e3b237cad0b58740ba89cc76f61057d77fd2ab33ae4ef11c8b088f0430893a` |
| ddr_firmware.elf | `8b80aea3deeafa0c3abb919bf97769198db2ab88681175a2f297ba6e5c8374d6` |
| application.img | `d53cf9cbf2f93654e5ab44215fc2a345fe594615e7a85a13bcdc66e926cce53d` |

Local evidence under `build/accelerator/`: `local-preflight.json`,
`local-http-board-results.json`, `local-browser/`, `lenet-host-results.json`,
`tensor-replay.txt` and the selected hardware directory's timing/utilization
reports. Build/device artifacts are excluded from Git.

Direct QSPI reload passed without downloading another ELF: UART reported DDR
calibration, `FLASH AND DDR CRC OK`, `DDR2 TEST PASS`, 100 Mbps link,
`HTTP READY` and `APPLICATION BOOT OK`. A physical removal/reapplication of power
after this installation was not observed as a separate test. Persistent device
verification and UART evidence are `local-flash-program-console.log` and
`local-flash-boot-uart.log` under `build/accelerator/`.
