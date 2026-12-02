# Initial full numerical FPGA offload acceptance

Historical first full-offload snapshot, 3 December 2026 (local date).
See [the later PIO optimization](pio_optimization.md) for the faster release. This profile replaces the historical
[MAC-only baseline](acceptance_report.md). All model arithmetic and classification
run in reusable FPGA MAC/vector RTL; MicroBlaze performs transfers and command
scheduling. See [the operator contract](full_offload.md).

## Verified before physical deployment

- Imported pretrained weights remain unchanged; generated asset checks pass.
- Production C scheduling with test-only MAC/vector MMIO emulation matches all
  6,070 supplied golden values and all 10,000 fixed-subset logits. Host accuracy
  is 982/1,000; this is not a physical FPGA result.
- RTL simulation passes signed GEMM/tails, exhaustive UINT8 conversion, all 32
  affine shifts with signed boundary/saturation/ReLU cases, negative pooling,
  argmax ties, split AXI channels, stalls, invalid accesses and abort/restart.
- Sanitized runtime/API tests and the matched BSP's actual lwIP core pass;
  all six boot tests pass. The API uses the hardware-produced class.
- Matched hardware/BSP/loader/DDR firmware were built with Vivado/Vitis 2025.2.

| Routed result | Measured |
|---|---:|
| Setup slack | +0.374 ns |
| Hold slack | +0.024 ns |
| Pulse-width slack | +0.206 ns |
| Slice LUTs | 30,339 / 63,400 |
| Slice registers | 56,218 / 126,800 |
| BRAM36 equivalents | 38.5 / 135 |
| DSP48E1 | 67 / 240, including 64 MAC lanes |

Existing timing-coverage limits remain: 193 no-clock pins and 317 unconstrained
internal endpoints, inherited from the platform's RMII/UART paths. The reported
slacks apply to constrained paths.

## Physical and persistent verification

The matched release passed 20 physical MNIST inputs, two from each class.
All 200 signed logits matched the pinned oracle and all 20 classifications were
correct. Hardware counters reported 281,640 MACs, 9,644 MAC cycles and 7,223
vector cycles per image: **16,867 cycles, 168.67 us at 100 MHz**. This is active
numerical compute time; PIO, scheduling and network service are additional.

| Physical 20-image run | Measured |
|---|---:|
| Mean on-board inference | 899.55 ms |
| Median / p95 / maximum inference | 897.50 / 934.40 / 942.00 ms |
| Mean HTTP request | 956.79 ms |
| Sequential throughput with concurrent health traffic | 1.045 images/s |
| Concurrent health requests | 101 |
| Maximum health response | 250.40 ms |
| Socket errors / busy retries | 0 / 0 |

Actual Chromium tests passed drawing, ten authentic presets, native 28x28 PNG
upload, exact logits, class display and timing counters at desktop/mobile sizes.
The physical HTTP regression passed health/model metadata, embedded assets,
malformed requests, binary CRC/sum, partial uploads, half-close, 100 repeated
requests and concurrent diagnostic/health jobs.

The pre-installation-tested bitstream, loader and DDR application were packaged
into an immutable MCS, verified against their source bytes, then programmed and
verified on QSPI. Direct QSPI reload passed without a subsequent JTAG ELF
transfer. UART reported:

```text
DDR calibrated
FLASH AND DDR CRC OK entry 80000000
DDR2 TEST PASS
auto-negotiated link speed: 100
HTTP READY
APPLICATION BOOT OK
```

This verifies reload from persistent storage. Physical removal/reapplication of
power after this installation was not observed as a separate test. A complete
1,000-image physical run was not executed for this release. The host's 982/1,000
result is **not claimed as FPGA accuracy**; 20/20 does not establish that rate.
No full 10,000-image accuracy or sustained batched throughput is claimed.

## Historical artifact identity

`build/accelerator/current/` selects the latest packaged release. This reference
snapshot and the previous MAC-only package remain in their immutable local
release directories for rollback. Build artifacts and
device-specific logs are ignored by Git.


| Installed artifact | SHA-256 |
|---|---|
| nexys_a7.mcs | `56dc420fb6f0ee240fe2bb1d4130102e78c78d40cf36a18986ba403f8f9ad7c9` |
| boot.bit | `ad139205f7ec29fbb6a355b224cf84c4b826a6499d9c128bcf893530d3b0f425` |
| fpga_bootloader.elf | `60509c4937de05fab85815ce639770b0db0f55f73e37a14238c92ba777cc14e3` |
| ddr_firmware.elf | `68bcb938e328ea4d76ab81e9593708efb98ee33bbdb03dbd608c8c6579f6ad5d` |
| application.img | `a1686d063fa6972cff87687bd3e2afb7b3a5a470e9b93ae7f823c4fdbe21f30f` |

Additional English comments were added after validation. C and RTL executable
tokens were checked unchanged, so these annotations do not change the installed
behavior. The hashes identify the actual tested/programmed binaries; a fresh
build may produce different hashes because source/debug metadata changes.

Local evidence: `full-preflight.json`, `full-http-board-results.json`,
`full-browser-desktop/results.json`, `full-browser-mobile/results.json`,
`full-flash-program-console.log` and `full-flash-boot-uart.log`, all beneath
`build/accelerator/`. Host evidence is `lenet-host-results.json`; routed reports
are beneath the hardware directory selected by `build/accelerator/hardware.json`.
