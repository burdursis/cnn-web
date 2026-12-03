# Resident model parameters — ABI 0.2

Startup uploads model parameters before the HTTP listener opens. Every normal
request, including the first, reuses them in FPGA RAM. The generic MAC, tensor engine and imported
parameter bytes are unchanged numerically. No DMA or fixed LeNet controller is
introduced. A matched ABI 0.2 bitstream and firmware are required.

## Startup preparation and request recovery

The runtime's `ai_prepare()` calls the FPGA backend's bounded preparation hook.
`main()` services `network_step()` between slices, enforces a five-second
preparation deadline through the runtime, and opens HTTP only after success.
UART prints `INFERENCE PREPARE START`, then `INFERENCE PREPARE OK`, then
`HTTP READY`. No dummy image or inference job is needed to initialize weights.
The startup owner blocks inference admission while loading. Timeout invokes
the normal synchronous cancellation contract and prevents HTTP startup.

`fpga_backend.c` checks both engines' model tags during preparation and job admission. A tag is the
first 32 bits of the exported parameter SHA-256 (currently `0x75CB8C11`), with
zero mapped to one because zero denotes an invalid cache. It is
an identity marker for trusted firmware, not an integrity/security checksum.

On a cache miss, the driver clears both tags, then uploads at most 16 words per
work slice. All five layers are uploaded before either tag is published. This
keeps network processing cooperative. Normal loading finishes before `HTTP READY`.
If a hardware cache tag is subsequently lost or mismatched, the same loader
can recover safely inside a request rather than using stale parameters.

The MAC has a new 48 KiB block RAM holding all weights. Each output channel's
K coefficients are padded to a four-byte boundary without changing their values.
All layers' biases fit in the existing 256-byte tensor bias RAM, with each
layer's base aligned to four bytes.

| Layer | K | Weight byte base | Stored weight bytes | Bias byte base | Stored bias bytes |
|---|---:|---:|---:|---:|---:|
| Conv1 | 25 | 0 | 168 | 0 | 8 |
| Conv2 | 150 | 168 | 2432 | 8 | 16 |
| FC1 | 256 | 2600 | 30720 | 24 | 120 |
| FC2 | 120 | 33320 | 10080 | 144 | 84 |
| FC3 | 84 | 43400 | 840 | 228 | 12 |
| Total | | | 44240 | | 240 |

Startup writes 11,060 weight words and 60 bias words. Every normal request
writes **zero weight/bias words**. Raw input still takes 196 word writes and
the ten final logits take three word reads. CPU writes to MAC A and B and CPU
reads from C are absent from the production path. Gather offsets and command
descriptors are still supplied by software for each inference.

```mermaid
flowchart LR
    CPU[MicroBlaze] -->|once: all weights| MODEL[48 KiB model RAM]
    CPU -->|once: all biases| BIAS[256-byte bias RAM]
    MODEL -->|LOAD_B: packed words| B[2 KiB parallel B banks]
    B --> MAC[64-MAC array]
    MAC --> AFFINE[Direct affine and ReLU]
    BIAS --> AFFINE
```

## Register additions

Bases remain AI64 `0x44B00000` and AITM `0x44B10000`. Both ABI registers now
read `2` (major 0, minor 2); capabilities are AI64 `7`, AITM `63`. The legacy
AIOP regression core retains its separate ABI 0.1. The driver rejects old
hardware instead of assuming a model cache exists.

| Peripheral / offset | Contract |
|---|---|
| AI64 `0x0C` | Existing START=1, CLEAR=2, ABORT=4; new LOAD_B=8 |
| AI64 `0x38` | Model source byte offset; aligned to 4, less than 49152 |
| AI64 `0x3C` | Read/write model identity tag; reset clears it |
| AI64 `0x40` | Read-only model capacity, 49152 bytes |
| AI64 `0x4000..0xFFFC` | Write-only model RAM aperture; aligned full-word writes |
| AITM `0x4C` | Read/write bias identity tag; reset clears it |

LOAD_B snapshots the stable N/K/source configuration by taking exclusive busy
ownership. It requires a nonzero model tag, N=1..8, K=1..256, and
`source + N*ceil(K/4)*4 <= 49152`. Out-of-range loads, unaligned accesses and
partial model writes fail with SLVERR. Configuration and model writes while
either the MAC or private local port owns the core are rejected.

The loader uses a synchronous model RAM read followed by a B-bank write, two
clocks per word. CPU schedules one load per output-channel group; convolution
spatial tiles reuse the already loaded B banks. There are 31 LOAD_B commands
per inference, followed by the unchanged 116 GEMM and 236 tensor commands.

Any accepted model RAM write invalidates the MAC tag, and any accepted bias
write invalidates the tensor tag. ABORT/CLEAR preserve completed model data
and tags; they stop the loader just as they stop GEMM. An already scheduled
on-chip write may finish on the abort/reset edge, with no writes after the
abort response. The next load repopulates every used B word.

An interrupted cold upload has no matching pair of tags and reloads completely
on the next request. Reset clears tags without clearing RAM; stale RAM is never
considered a valid model. Restarting only the software runtime can reuse a fully
committed matching hardware cache. Changing the parameter digest reloads it.

## Counters and performance scope

The API adds `model_cache_hit`, `model_upload_words`, `bias_upload_words` and
`model_load_cycles`. `model_cache_hit=false` marks a recovery request, which includes
the one-time PIO reload in its inference latency. A normal request reports true
and zero upload words. The browser displays whether the model was loaded or
reused. Board tests record these fields and report warm latency separately.

| Hardware work | Cycles/image |
|---|---:|
| GEMM (`mac_cycles`) | 9644 |
| Local tensors (`operator_cycles`) | 172322 |
| Model RAM to B (`model_load_cycles`) | 22120 |
| Sum (`accelerator_cycles`) | 204086 |

Active time is 2040.86 us at 100 MHz. The increase from the historical 1819.66 us
adds internal weight transfers that were previously CPU PIO outside the hardware
counters; it is not a measured end-to-end regression. CPU model uploads,
descriptor handling, command gaps and HTTP remain outside active time.

The older [227.95 ms result](local_tensors_acceptance.md) belongs to per-image
PIO weight uploads. The current physical comparison below uses the same ordered
20 inputs and concurrent health traffic, with all parameters prepared at startup.

## Physical acceptance — 4 December 2026 (Europe/Istanbul)

The combined image was programmed and verified in QSPI on the Nexys A7-100T.
Direct flash reload reported `FLASH AND DDR CRC OK`, `DDR2 TEST PASS`,
`INFERENCE PREPARE START`, `INFERENCE PREPARE OK`, `HTTP READY` and
`APPLICATION BOOT OK`, in that order. No JTAG ELF download was needed.

The `--require-preloaded` board test passed 20/20 predictions and all 200 signed
logits matched the pinned reference. Every request, including the first after
startup, reported `model_cache_hit=true`, zero weight words and zero bias words.
The first inference took 95 ms. Raw-input, label and reference-logit hashes
match the previous local-tensor 20-image report exactly.

| Metric | Per-image PIO weights | Startup-resident parameters |
|---|---:|---:|
| Mean inference | 227.95 ms | 105.45 ms |
| Median / p95 / maximum inference | 230 / 235 / 235 ms | 101.5 / 120 / 120 ms |
| Mean HTTP wall time | 283.28 ms | 163.27 ms |
| Sequential throughput with health traffic | 3.523 images/s | 6.119 images/s |
| Health requests / socket errors | 27 / 0 | 27 / 0 |

Mean inference is 53.74% shorter (2.16x) in this short comparison. This is not a
full 1,000-image physical accuracy result or sustained-throughput guarantee.
No separate removal/reapplication of board power was observed; persistent flash
program/verify and direct QSPI reload were verified.

Evidence under `build/accelerator/`: `resident-startup-preflight.json`,
`resident-startup-flash-program-console.log`, `resident-startup-flash-boot-uart.log`
and `resident-startup-flash-boot-command.log`.

Physical HTTP acceptance also passed 100 repeated diagnostic transfers,
malformed input, half-close, partial uploads and concurrent health/diagnostic
jobs. Real Chromium passed drawing, all ten authentic presets, exact signed
logits and native PNG upload at desktop/mobile sizes. Evidence is
`resident-startup-http-board-results.json` and `resident-startup-browser/`.

## Implemented hardware

The rebuilt Vivado 2025.2 design passes constrained setup/hold timing at 100 MHz:
WNS +0.279 ns, WHS +0.018 ns, pulse-width slack +0.206 ns. Integrated use is
33,844 LUTs, 56,114 registers, 56/135 BRAM36 equivalents and 68/240 DSPs.
The additional model RAM uses 16 RAMB36 blocks for its 48 KiB logical capacity.
Inherited coverage limits remain 193 no-clock pins and 317 unconstrained
internal endpoints; these slacks apply to constrained paths. Reports are in
`build/accelerator/hardware-eb28v0ta/{timing,utilization,drc}.rpt`.

## Verification and deployment

```sh
make accelerator-test AMD_ROOT=/path/to/2025.2
make http-test
make boot-test
make http-browser-test
```

The production scheduler with ASan/UBSan matches all 10,000 reference logits on
1,000 fixed inputs. Assertions check startup upload, zero uploads in the first
and all later requests, admission while preparing, startup timeout/retry,
software restart, missing/mismatched tags, interrupted cold initialization,
cancellation, timeout and injected tensor/loader/GEMM failures. Integrated RTL
replays startup upload followed by two complete inferences and verifies 6070 golden bytes
in each. Dedicated RTL checks cover maximum/tail loads, the last model word,
invalid bounds, split AXI channels, backpressure, tag invalidation and abort/reset.

Build hardware, platform, firmware and release using the existing
[accelerator targets](bringup.md#build-and-volatile-deployment). The source
change requires rebuilding hardware as well as firmware. Package/program steps
remain separate; an older installed flash image is not updated by compiling.

The matched hardware, BSP, bootloader and DDR firmware have been rebuilt and
packaged. `build/accelerator/current/nexys_a7.mcs` selects the immutable
`flash-release-0opgoslp` release, with SHA-256
`eeed26eeaa3df326e3cbb0bc3c6a8da4b303dad0e6bac7d89d9b8d61d3850e6b`.
Package contents and all manifest hashes were verified against the matched
artifacts. Sanitized host/real-lwIP, RTL, boot and offline browser tests pass;
the browser fixture verifies both the loaded and reused model messages.
This image is now installed and verified on the board as described above.
The distributable [v0.2.0 installer](../../../releases/README.md) contains the
same matched files, a standalone programmer, notices and SHA-256 checksums.
