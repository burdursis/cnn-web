# Historical PIO scheduling optimization

The later [FPGA-resident tensor profile](local_tensors_acceptance.md) removes
CPU intermediate transfers and supersedes this release. Measurements and
artifact hashes below preserve the earlier baseline.

The first full-offload release spent most of its end-to-end latency transferring
and arranging bytes. This update optimizes that same MicroBlaze adapter while
retaining both numerical FPGA engines and their register interfaces. It changes
no model parameter, quantization rule, operator count or hardware timing.

## Changes

- Precompute 2x2 pool-window addresses once per convolution layer.
- Precompute accumulator-register and NHWC-output positions per tile, removing
  variable division/modulo from the per-element transfer loops.
- Pack immutable bias bytes per tile, then transfer those words directly.
- Select weight versus activation transfer once per slice; keep operand row
  pointers and counters local rather than repeatedly reading uncached globals.
- Compile only `fpga_backend.c` with `-O2` and
  `-fno-tree-loop-distribute-patterns`. Network, runtime, loader and BSP options
  retain their existing settings. The latter flag prevents loop-to-libc rewrite.

Address tables and bias words arrange existing bytes; they perform no neural
arithmetic. Input conversion, all MACs, bias/ASR/saturation/ReLU, max-pooling and
classification still execute in FPGA RTL. PIO scratch, 16-word work slices,
network service opportunities, five-second deadlines and abort ownership remain
unchanged. This is a bounded LeNet adapter, not an arbitrary graph loader.
Its offsets fit 16 bits within the existing 4 KiB activation buffers; the pool
address table holds the largest imported layer's 864 pooled outputs.

The linked DDR application grows by 576 bytes of text and 1,536 bytes of BSS.
The loader/BRAM allocation and all FPGA resources are unchanged. DMA and direct
MAC-to-vector/activation-memory connections remain possible later improvements.

## Verification and measured effect

The optimized production scheduler passes ASan/UBSan at `-O2`: all 6,070 supplied
intermediate values and all 10,000 fixed-subset logits match the pinned oracle.
The host result remains 982/1,000 and is not a physical FPGA accuracy claim.
Both engines' injected error, cancellation, deadline and reuse tests pass.
Sanitized HTTP/runtime tests and the matched BSP's actual lwIP core also pass.

The physical comparison uses the same ordered 20 authentic images (two per
class), identical raw-input/label/reference hashes and concurrent health traffic.
Every output logit matches in both runs and all 20 classes are correct.
These are short-run observations, not a sustained-throughput or full-subset
accuracy measurement; network timing varies between runs.

| Metric | Initial full offload | Optimized adapter |
|---|---:|---:|
| Mean on-board inference | 899.55 ms | 478.05 ms |
| Median / p95 / maximum inference | 897.50 / 934.40 / 942.00 ms | 470.50 / 501.95 / 520.00 ms |
| Mean HTTP wall time | 956.79 ms | 545.78 ms |
| Sequential throughput with health traffic | 1.045 images/s | 1.832 images/s |
| Health requests / socket errors | 101 / 0 | 59 / 0 |
| Maximum health response | 250.40 ms | 330.52 ms |

Mean inference is **46.86% shorter (1.88x)**; mean HTTP wall time is 42.96%
shorter. The hardware counter sum remains **16,867 cycles / 168.67 us at
100 MHz**, because the numerical work is identical. The UI reads that counter;
its inference and total-request displays reflect the reduced transfer overhead.
The health maximum did not improve in this small sample; no improved worst-case
network-latency guarantee is claimed.

Local evidence under `build/accelerator/`: `full-preflight.json` (baseline),
`speed-preflight.json` (optimized), `lenet-host-results.json` and
`speed-ddr-uart.log`. Device logs/build artifacts remain excluded from Git.

## Browser and persistent installation

Actual Chromium tests passed drawing, ten authentic MNIST presets, native PNG
upload, exact logits and timing displays in desktop/mobile layouts. The same
validated DDR application was packaged with the matched FPGA/BRAM loader and
programmed/verified on QSPI. Reload verification is recorded below.

The previous full-offload package is retained locally for rollback. The current
package is selected by `build/accelerator/current/`; build outputs are ignored
by Git. Installed artifact identity:

| Artifact | SHA-256 |
|---|---|

| nexys_a7.mcs | `abc1a80d7468f308245816c1d57eeac602ce507a9d5740598642ad76ba0bc1ef` |
| boot.bit | `2631847910932e68cc9fd641234bd6f67c6d9f6c3a0031781e3e8c9f578acfbb` |
| ddr_firmware.elf | `6c343c411b0724e1bf7c0ed6154e75bfce69f9a1b1597daf07d67f387d4a8bc6` |
| application.img | `00514186454dacc0a322c56b1f0ad6c5d1fbf35fc07ae503798e11f336b9c1c2` |

Direct QSPI reload passed without downloading another ELF: UART reported DDR
calibration, `FLASH AND DDR CRC OK`, `DDR2 TEST PASS`, 100 Mbps link,
`HTTP READY` and `APPLICATION BOOT OK`. This verifies persistent-storage reload;
a separate physical power-disconnect/reconnect test was not observed.
See local `speed-flash-program-console.log` and `speed-flash-boot-uart.log`.
