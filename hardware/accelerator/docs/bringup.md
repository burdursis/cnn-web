# AI64 build and deployment

The current [local-tensor profile](local_tensors.md) keeps intermediate tensors
in FPGA block RAM and connects MAC C directly to bias/ReLU. It replaces the
activation-transfer path described below; the build, boot and MAC register
contracts remain the same. Its tensor ID/ABI/registers and timing are documented
in that profile. The following operator placement and timing describe the
previous PIO baseline.

This implementation follows the user's subsequent request to move directly to
FPGA inference. It uses the pinned pretrained LeNet parameters without training
or requantization. All 281,640 convolution/dense products run in our generic
64-MAC RTL. The generic vector engine converts raw pixels, adds bias, applies floor
ASR7/saturation/ReLU, pools and selects the signed maximum. MicroBlaze only
packs/transfers bytes and schedules commands. There is no
production CPU CNN fallback. The separate CRC32 diagnostic remains available.

The earlier [architecture](architecture.md) describes a future DMA/descriptor
interface. **Bring-up ABI 0.1 is deliberately distinct from proposed ABI 1.1.**
There is no DMA, accelerator interrupt or autonomous graph interpreter in
this version. All numerical model operators run in RTL. Future models can use the same bounded GEMM tile by implementing a
model adapter; this is not an arbitrary-model loader.

## Hardware and arithmetic

`rtl/ai_tile_core.sv`, wrapped by `rtl/ai_tile_axi.v`, implements an 8x8 signed
INT8 outer product with 64 signed INT32 accumulators. Runtime M,N=1..8 and
K=1..256 mask tails. START clears every accumulator. A registered operand stage
allows timing closure at 100 MHz. Each invocation records K+1 busy cycles.
INT32 cannot overflow for these bounds, including full-range INT8 operands.
No weights, convolution dimensions, class count or layer order are in RTL.

LeNet uses 116 tiles: 72 Conv1, 16 Conv2, 15 FC1, 11 FC2 and 2 FC3. The total is
9,528 product cycles plus 116 pipeline cycles = **9,644 core cycles/image**.
The vector engine adds 7,223 cycles for preprocessing, affine/ReLU, pooling
and classification. Combined numerical work is **16,867 cycles, 168.67 us**
at 100 MHz, excluding full inference latency. PIO, uncached data reads,
tensor addressing and network work
dominate this first demo. Dense layers use only one of eight rows.

The accelerator extends a copy of the preserved boot BD. Control is mapped at
**0x44B00000..0x44B0FFFF**, data only, through SmartConnect M06. The vector engine is data-only at
**0x44B10000..0x44B1FFFF** through M07. See its
[operator register map and pipeline](full_offload.md). The existing
DDR range, Ethernet interrupt, PHY, reset, pins, QSPI interface and clocks are
preserved. A 4 KiB MicroBlaze instruction cache covers DDR only
(0x80000000..0x87FFFFFF), via a third SmartConnect input; data cache stays off.
The DDR application's main invalidates/enables the instruction cache. The loader
retains its cache/vector handoff. Live ELF replacement disables MSR cache and
interrupt enables before download, then lets the new application initialize.
With MicroBlaze's configured always-used cache interface, DDR instruction fetch
uses M_AXI_IC even when allocation is disabled. The isolated build validator
therefore requires that DDR instruction path explicitly; the preserved boot
validator's default still requires its original M_AXI_IP path.
The uncached initial build timed out after five seconds while packing Conv1;
instruction fetch and repeated coordinate division were the CPU bottleneck.

## Register ABI 0.1

All offsets are relative to 0x44B00000. Word accesses are little endian.

| Offset | Register | Contract |
|---|---|---|
| 0x00 | ID | 0x41493634 (AI64) |
| 0x04 | ABI | 0x00000001 (major 0, minor 1) |
| 0x08 | Capabilities | 3: GEMM and PIO |
| 0x0C | Control, write | 1 START, 2 clear completion/error, 4 ABORT |
| 0x10 | Status | busy bit 0, done bit 1, error bit 2 |
| 0x14,0x18,0x1C | M,N,K | Full-word writes; M,N 1..8, K 1..256 |
| 0x20 | Cycles | Busy cycles for the last/current invocation |
| 0x24 | Error code | 1 for invalid START/control |
| 0x28 | MAC count | 64 |
| 0x2C | Maximum M/N | 0x00080008 |
| 0x30 | Maximum K | 256 |
| 0x34 | Operand scratch bytes | 4,096 |
| 0x1000..0x17FF | A, write | Eight row banks, 256 bytes each |
| 0x2000..0x27FF | B, write | Eight column banks, 256 bytes each |
| 0x3000..0x30FF | C, read | INT32 at 4*(row*8+column) |

A[row,k] is at 0x1000+row*256+k; B[k,column] is at
0x2000+column*256+k. Scratch accepts byte strobes on aligned word writes.
Scratch is not reset; callers must populate all used bytes before START.
Unsupported/unaligned accesses return AXI SLVERR. Scratch/config writes and C
reads while busy are rejected; ABORT remains accepted. AW and W are latched
independently. Responses remain stable until accepted. ABORT clears the owner
state and accumulators synchronously; there are no asynchronous DDR writes.

The software adapter retains the imported OIHW/OI order, lowers spatial rows to
GEMM and reuses B across spatial tiles. It precomputes coordinate offsets without
modifying coefficients. Bias is added once after the complete K reduction.
The exact [model arithmetic](implementation_plan.md#arithmetic-contract-and-preprocessing)
applies. The result is ten signed INT8 Q1.7 logits, not probabilities.

## Runtime and browser

`fpga_backend.c` owns two 4 KiB activation buffers and one physical engine. Its
admission hook rejects a second FPGA owner before borrowing the input. Each
cooperative call handles at most 16 packed words or accumulator transfers;
network input and lwIP timers run between calls. Five-second timeout and
disconnect cancellation issue ABORT to both engines before freeing request storage. Diagnostic
CPU work can still run in the other runtime job slot.

The backend probes ID, ABI and capabilities before advertising MNIST available.
An older preserved boot bitstream has no pair of MAC/vector base macros in its BSP, so builds
against it remain safe and advertise MNIST unavailable. No MMIO probe is emitted
in that build. Use the matched bitstream and ELF from this build for inference.

`GET /examples.json` contains ten labeled, authentic raw MNIST examples. Preset
selection sends those exact 784 bytes. Native 28x28 image uploads preserve pixel
positions; other uploads/drawings use the documented UI normalization. The API
reports `execution: fpga-all-operators-pio`, `accelerated_macs`, and
`accelerator_cycles`, `mac_cycles` and `operator_cycles`; signed score bars are labeled logits. Raw input transport
is UINT8, while internal values and output logits use Q1.7 scale 1/128.
The result panel shows on-board inference milliseconds, FPGA active
microseconds (cycles / reported `accelerator_clock_hz`), browser-measured total
HTTP request milliseconds and equivalent FPS (1 / that request's duration).
Equivalent FPS is reciprocal latency for the current request, not sustained
batch throughput. CPU diagnostics leave FPGA timing blank.

## Build and volatile deployment

Use Vivado/Vitis 2025.2 with Artix-7 support and `AMD_ROOT=/path/to/2025.2`:

```sh
make accelerator-hardware
make accelerator-platform
make accelerator-firmware
make accelerator-release
```

The hardware receipt selects an isolated build directory. Each hardware version
has a separate Vitis workspace. The release checks the original boot memory map,
new cached instruction path, tile mapping, matching XSA and physical BRAM image.
Artifacts are `build/accelerator/firmware/{boot.bit,ddr_firmware.elf,application.img}`;
`release.json` records hashes. Hardware timing and utilization reports live in
the directory recorded by `build/accelerator/hardware.json`.

Start `hw_server`, capture /dev/ttyUSBX at 115200 baud, then program FPGA SRAM:

```sh
vivado -mode batch -source hardware/scripts/boot/board.tcl -tclargs sram build/accelerator/firmware/boot.bit
xsdb firmware/scripts/download_http.tcl build/accelerator/firmware/ddr_firmware.elf
```

Wait for the SRAM bootloader's `APPLICATION BOOT OK` before the ELF download.
That boot establishes calibrated DDR and interrupt veneers using the existing
flash payload. Wait for `HTTP READY` after download; open http://192.168.1.50.
These commands program volatile FPGA SRAM and DDR only. They do not write QSPI;
a power cycle restores the commissioned persistent design and application.

## Persistent QSPI package

The user subsequently authorized persistent installation. The validated AI64
package is now programmed into QSPI; automatic flash reload passed loader/DDR
CRC, DDR test, 100 Mbps link and HTTP startup without any JTAG ELF download.
The earlier SRAM-only deployment section remains useful for development.

```sh
make accelerator-flash-image
make accelerator-flash-program   # writes QSPI, includes device verification
make accelerator-flash-boot      # starts the stored image
```

`flash-image` snapshots the matched bit/loader/application into an immutable
`build/accelerator/flash-release-*` directory, verifies the MCS contents and only
then switches `build/accelerator/current`. It does not program the board.
The original `make boot` and its `flash-program` target retain their original
build tree. See the [architecture/run guide](../../../docs/architecture_and_running.md).

## Verification

```sh
python3 tools/export_lenet_assets.py --check
python3 tools/embed_web.py --check
python3 tests/test_lenet_pipeline.py
python3 tests/test_ai_tile.py
make http-lwip-test BSP=build/accelerator/vitis-HARDWARE_NAME/nexys_a7_platform/microblaze_0/standalone_microblaze_0/bsp
make boot-test
make http-browser-test
python3 tools/test_mnist_board.py --count 1000
python3 tools/test_http_board.py --mnist --report build/accelerator/http-board-results.json
python3 tests/test_live_browser.py --mnist
```

The host reference runs the **production C scheduler and packing**, substituting
only test-only emulation of MAC and vector MMIO. ASan/UBSan compare all 6,070
intermediate golden values and all 10,000 logits across 1,000 authentic images
with the pinned numerical oracle. It measures 982/1,000 correct on that fixed
subset. This host result must not be represented as hardware accuracy.
Independent RTL simulation covers signed products, maximum/tail shapes, strobes,
split AW/W channels, response backpressure, invalid accesses and abort/restart.
The host scheduler tests also inject a hardware error, hold the engine busy,
cancel during execution and trigger its deadline, verifying abort and reuse.
The board test compares actual HTTP logits and counters for every image while
concurrently requesting health. See its generated report for separately measured
hardware accuracy and full latency. See [physical acceptance](full_offload_acceptance.md).
No full 10,000-image accuracy is claimed.
