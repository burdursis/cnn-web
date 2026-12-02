# Historical MAC-only physical acceptance

This report preserves the commissioned MAC-only baseline. The replacement
with all numerical operations in RTL has a separate
[full-offload acceptance report](full_offload_acceptance.md).
The reference snapshot was built with Vivado/Vitis 2025.2 for Nexys A7-100T.
It uses unchanged pretrained LeNet parameters from upstream commit
`d06a9b88ec563976aa9b6176f3589d1081f03b4f`. No training or rescaling was performed.
Later English-only comments/documentation do not change model arithmetic.
Generated artifacts, device logs and captures remain excluded from Git.

## Persistent installation

The matched bitstream, BRAM loader and DDR application were packaged into one
MCS, verified byte-for-byte against the source configuration/application, then
programmed and verified on QSPI. Automatic reload from QSPI passed without any
JTAG ELF download. UART reported:

```text
DDR calibrated
FLASH AND DDR CRC OK entry 80000000
DDR2 TEST PASS
auto-negotiated link speed: 100
HTTP READY
APPLICATION BOOT OK
```

This verifies flash reload. A physical removal/reapplication of power after
installation was not observed as a separate acceptance test.

| Reference flashed artifact | SHA-256 |
|---|---|
| nexys_a7.mcs | `86adda0b1551782a6b7573ded2ebc53ae9c0503251b67f3cf900a6f5b6a94628` |
| boot.bit | `0205b45afe93a09183225241324e2b04c602e4c07c1cec38881e370e3322de26` |
| fpga_bootloader.elf | `79c65d423741ce78870ba1924c3cab9451ed6ed36b39ce08d67e569d03082583` |
| ddr_firmware.elf | `2d84000ace2b08ac92ab02caad05843bcee1638bd4cd18158fa8cb1bda906925` |
| application.img | `1d9959b56a0b4f8c9ebf5d5536be1732df744271da27edd3769a709cf9b498c1` |

This historical package is retained in its immutable release directory;
`build/accelerator/current/` selects the latest packaged release. English comment
changes in editable web assets require ordinary asset regeneration/rebuilding
for a new binary; the hashes above identify the snapshot actually programmed.

## Numerical and protocol checks

- Production C scheduling, packing and epilogues with a test-only MAC emulator:
  all 6,070 provided intermediate golden values and all 10,000 fixed-subset logits
  match the pinned oracle. Host correctness is 982/1,000, not hardware accuracy.
- Production RTL simulation: signed GEMM, maximum/tail sizes, byte strobes,
  separate AW/W arrival, response backpressure, invalid accesses and abort/restart.
- Host job admission, cancellation, busy timeout and injected hardware errors pass.
- Production HTTP/runtime and actual BSP lwIP core pass binary transfer,
  malformed input, ownership, retransmission, half-close and repeated requests.
- Existing boot compatibility: all six tests pass.
- The same final package passed 20 physical MNIST cases before programming:
  every signed logit matched and all 20 classifications were correct. Concurrent
  health requests completed without transport errors in this short run.
- The performance UI passed real browser tests before formatting. After
  formatting, HTML elements/attributes/text and executable JS/CSS tokens were
  verified equivalent. The CPU diagnostic leaves FPGA compute time blank.

The latest 1,000-image physical attempt stopped after 828 validated images when
the board was power cycled during the temporary SRAM deployment. Earlier
attempts also stopped on transport or single-engine busy responses. These
partial runs are not combined into a complete hardware accuracy result.
**A completed 1,000-image FPGA accuracy measurement is not claimed.** The
additional post-installation inference batch was not run.

## Performance of the final pre-installation snapshot

The 20-image physical run measured mean job latency 772.65 ms,
median 750.00 ms, p95 878.00 ms and
maximum 992.00 ms. Mean HTTP wall time was
830.18 ms. Observed sequential throughput with concurrent
health traffic was 1.204 images/second.

Each image completes 116 tile commands, 281,640 scheduled MACs and 9,644
hardware-reported core cycles. At 100 MHz, core-active time is 96.44 microseconds.
It excludes PIO transfers, CPU preparation/epilogues and HTTP. Browser equivalent
FPS is reciprocal request latency rather than sustained batch throughput.

## Routed hardware

| Result | Measured |
|---|---:|
| Worst setup slack | +0.346 ns |
| Worst hold slack | +0.007 ns |
| Worst pulse-width slack | +0.206 ns |
| Slice LUTs | 28,554 / 63,400 |
| Slice registers | 54,493 / 126,800 |
| BRAM36 equivalents | 38 / 135 |
| DSP48E1 total | 67 / 240 |
| Accelerator DSP48E1 | 64 |

These results apply to the constrained paths. Inherited RMII/UART limitations
remain: 193 no-clock pins and 317 unconstrained internal endpoints. No new
coverage of those baseline paths is claimed. RTL comment edits were verified
token-identical to the simulated/routed source; they add no hardware changes.

All Conv/dense MACs run in the generic FPGA array. MicroBlaze handles packing,
bias, ASR7/saturation, ReLU, pooling and signed argmax. DMA, hardware pooling,
arbitrary graph loading and full 10,000-image accuracy remain future work.
See the [architecture/run guide](../../../docs/architecture_and_running.md) and
[bring-up details](bringup.md) for reproduction and bounds.
