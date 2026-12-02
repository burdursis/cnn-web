# Architecture and running the demo

The Nexys A7-100T recognizes handwritten MNIST digits using pretrained LeNet
parameters and a reusable 64-MAC INT8 accelerator. MicroBlaze manages networking
and model scheduling. Every convolution and dense-layer multiply-accumulate
runs on the FPGA. No training or parameter requantization is performed.

## Source map

Firmware paths below are relative to `firmware/apps/ddr_firmware/src/`.

| File | Responsibility |
|---|---|
| `main.c` | Startup, DDR checks, network/HTTP initialization, main loop |
| `network/network.c` | EthernetLite/lwIP setup and network timers |
| `network/http_server.c` | TCP connections, HTTP transfers and connection lifetime |
| `api/api_routes.c` | Request validation, model submission and JSON serialization |
| `inference/inference.c` | Backend selection, job lifetime, deadlines and cancellation |
| `inference/model_registry.c` | Model IDs, tensor shapes, dtypes and quantization metadata |
| `inference/fpga_backend.c` | LeNet-to-GEMM lowering, operand packing and CPU epilogues |
| `inference/ai_tile_io.h` | Named register offsets and control/status bits |
| `inference/ai_tile_io.c` | MMIO access through the XSA-generated base address |
| `web/app.js` | Drawing, presets, API requests, predictions and timing displays |
| `web/preprocess.js` | Conversion to a raw 28x28 pixel tensor |

`hardware/accelerator/rtl/ai_tile_core.sv` contains the generic MAC array and
AXI-Lite interface. `ai_tile_axi.v` is its Vivado block-design wrapper.
`tools/accelerator_build.py` builds the isolated hardware/BSP/firmware and flash
package. The original boot build remains available.

`lenet_weights.c`, `examples.json` and `web_resources.c` are generated files.
Edit their source assets or generators rather than the generated numeric arrays.
Use `.clang-format` for maintained C and JavaScript sources.

## Request dataflow

```mermaid
flowchart TD
    UI[Browser: drawing, PNG or authentic MNIST preset]
    HTTP[Ethernet and lwIP HTTP server]
    API[API tensor validation]
    JOB[Runtime job and deadline management]
    MODEL[LeNet adapter: tensor addressing and tile packing]
    FPGA[Generic 8x8 signed INT8 MAC array]
    CPU[MicroBlaze: bias, ASR7, saturation, ReLU and pooling]
    JSON[Signed logits, prediction and timings]
    UI -->|784 raw UINT8 bytes| HTTP --> API --> JOB --> MODEL
    MODEL -->|AXI-Lite PIO: operands and M/N/K| FPGA
    FPGA -->|INT32 results| CPU
    CPU -->|next layer| MODEL
    CPU -->|final layer| JSON --> UI
```

The browser performs no neural inference. HTTP routes do not interpret layers
or access accelerator registers. Model-specific lowering is confined to the
backend adapter, keeping the server and MAC hardware reusable.

## Hardware/software division

The RTL implements bounded matrix multiplication:

```text
C[M,N] = A[M,K] * B[K,N]
M,N = 1..8; K = 1..256
signed INT8 * signed INT8 -> INT32 accumulation
```

The 64 MACs form an 8x8 outer-product array. Each clock broadcasts eight A and
eight B operands. Runtime M/N masks handle tail tiles. The RTL contains no model
weights, convolution dimensions, class count or fixed CNN layer controller.

MicroBlaze lowers convolution windows into A rows and weights into B columns.
This version uses programmed I/O (PIO), not DMA. Operand packing and MMIO
transfers dominate full inference latency; core-active time is much smaller.

The cooperative adapter advances through these phases:

```text
INPUT -> LOAD_B -> LOAD_A -> START_TILE -> WAIT_TILE -> READ_C
                    ^                                  |
                    +----------- next tile ------------+

After each convolution: POOL, then the next layer.
After the final dense layer: return ten signed logits.
```

Each `step()` handles at most 16 operand words/results or 32 pooling outputs,
then returns to the network main loop. There are two software job slots and
one physical FPGA engine. A second FPGA owner receives `busy`. The separate
CRC32/pixel-sum CPU diagnostic checks transport integrity and is not inference.

## Model and arithmetic

```text
28x28x1
 -> valid 5x5 Conv, 6 channels -> ReLU -> 2x2 MaxPool
 -> valid 5x5 Conv, 16 channels -> ReLU -> 2x2 MaxPool
 -> NHWC flatten: 256
 -> FC 120 -> ReLU -> FC 84 -> ReLU -> FC 10
 -> signed argmax
```

Parameters come unchanged from the pinned `mjao1/cnn-fpga` memory files.
Weights/internal activations use signed Q1.7, scale 1/128 and zero point zero.

```text
input_q = (127 * raw_pixel + 127) / 255
acc = sum(all INT8 products) + signed_bias * 128
q = clamp(floor(acc / 128), -128, 127)
apply ReLU only in hidden layers
```

Negative shifts round toward negative infinity: -129 becomes -2 after ASR7.
Saturate once after the complete reduction. The source export already applied
its FC scaling; do not apply it again. Outputs are logits, not probabilities.
Authentic presets send their original pixels without cropping or centering.
Native 28x28 uploads retain pixel positions; drawing normalization is a UI
convenience rather than a claimed step in the original training pipeline.

Each image requires 281,640 MACs and 116 tile commands. Including operand
pipeline cycles, the core reports 9,644 cycles, or 96.44 microseconds at 100 MHz.
This is not the complete inference or HTTP-request duration.

### Why FPGA compute time stays constant

The current engine has no data-dependent early exit or zero skipping. Every
28x28 image executes the same layer shapes and tile schedule. Pixel values
change accumulator results, not the number of clocks.

| Layer | Tiles | K | Busy cycles: tiles * (K+1) |
|---|---:|---:|---:|
| Conv1 | 72 | 25 | 1,872 |
| Conv2 | 16 | 150 | 2,416 |
| FC1 | 15 | 256 | 3,855 |
| FC2 | 11 | 120 | 1,331 |
| FC3 | 2 | 84 | 170 |
| Total | 116 | | 9,644 |

The backend reads each completed command's hardware counter at `AI_TILE_CYCLES`
and sums it. The browser divides that sum by the reported 100 MHz clock:
`9644 / 100000000 * 1000000 = 96.44 us`. The display is therefore constant for
this model even though it is based on real counter reads. PIO transfers, input
conversion, CPU epilogues, network traffic and browser scheduling are excluded
from the core counter, so inference and total-request times can vary. A model
with different M/N/K or a future engine with conditional execution may differ.

## Platform and boot

| Component | Configuration |
|---|---|
| FPGA | Artix-7 XC7A100T; MicroBlaze and tile at 100 MHz |
| BRAM | 128 KiB for loader and interrupt-vector forwarding |
| DDR2 | 128 MiB at `0x80000000..0x87FFFFFF` |
| AI64 | Data-only `0x44B00000..0x44B0FFFF`, ABI 0.1 PIO |
| Cache | 4 KiB instruction cache over DDR; data cache disabled |
| Network | Preserved EthernetLite/LAN8720A and lwIP RAW stack |
| HTTP | Configurable example default: `http://192.168.1.50` |

```text
QSPI bitstream -> FPGA configuration -> BRAM bootloader
 -> DDR calibration -> application header/CRC validation
 -> application loaded into DDR -> DDR test -> Ethernet/lwIP -> HTTP READY
```

Flash layout is unchanged: the first 4 MiB contain configuration/BRAM loader;
the application starts at `0x400000`; the final 256 KiB remain reserved.
One validated MCS combines configuration and application at those addresses.
Downloading an ELF to DDR alone is temporary and does not survive power loss.

## Build and program

Use Vivado/Vitis 2025.2 with Artix-7 support. Configure the installation path:

```sh
export AMD_ROOT=/path/to/2025.2
make accelerator-hardware
make accelerator-platform
make accelerator-firmware
make accelerator-release
make accelerator-flash-image
```

After editing web assets, run `make web-assets` before rebuilding firmware.
The weight exporter embeds the existing bytes; it does not train or quantize.

`build/accelerator/current/nexys_a7.mcs` points to an immutable, verified
`flash-release-*` snapshot. Packaging does not program the device.

```sh
make accelerator-flash-program   # persistent write, including device verification
make accelerator-flash-verify    # optional independent device verification
make accelerator-flash-boot      # reload from QSPI
```

Set JP1 to SPI Flash. UART runs at 115200 8N1; choose the serial device and
JTAG target for your machine. After `HTTP READY`, open the board URL, select an
authentic preset and press **Predict digit**. The original `make boot` and
`flash-program` targets retain their separate baseline build tree.

## Timing displays and validation

| Display | Meaning |
|---|---|
| Inference time | On-board preparation, FPGA work and CPU epilogues; 1 ms resolution |
| FPGA compute | Active core cycles divided by the reported clock frequency |
| Total request | Browser wall time including HTTP transfer |
| Equivalent FPS | Reciprocal of this request's duration, not sustained batch throughput |

The production C scheduler/epilogues with test-only MAC emulation match all
6,070 golden intermediate values and 10,000 logits for the fixed 1,000-image
subset. Host correctness is 982/1,000. This is separate from physical FPGA
accuracy; interrupted board runs are not complete measurements.

```sh
make accelerator-test
make boot-test
make http-test
make http-browser-test
python3 tools/test_mnist_board.py --count 1000
```

See the [physical acceptance report](../hardware/accelerator/docs/acceptance_report.md),
[register/build details](../hardware/accelerator/docs/bringup.md), and
[parameter inventory](../models/mnist_lenet5/README.md). Future models need
validated metadata, parameters and lowering adapters. The same bounded GEMM
tile can be reused; unsupported shapes or operators must fail explicitly.
