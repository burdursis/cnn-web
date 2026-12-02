# Historical complete numerical inference offload

The later [local-tensor architecture](local_tensors.md) replaces CPU-mediated
activation transfers and uses a distinct AITM identity at the same tensor base.
The AIOP register map and cycle totals below document the earlier profile.

This profile replaces the initial MAC-only hybrid demo. MicroBlaze retains
HTTP, buffer ownership, tensor addressing, byte transfers and command scheduling.
Every model value transformation and the final classification decision execute
in FPGA RTL. There is no CPU numerical fallback for the real model.

| Model operation | Hardware implementation |
|---|---|
| Raw UINT8 to internal Q1.7 | Vector `U8_Q17`, exact `(127*p+127)/255` |
| Conv/dense dot products | Existing reusable 64-MAC INT8/INT32 GEMM tile |
| Bias, floor shift, saturation, ReLU | Vector `AFFINE`, shift 7, hidden-layer ReLU flag |
| MaxPool 2x2 | Vector `MAX4`, signed comparisons |
| Flatten | NHWC linear view, no numerical transformation |
| Predicted class | Vector `ARGMAX`, signed comparison, first index wins ties |

Formatting raw logits into JSON/display scores is presentation, not a model
operation. The API takes the backend's hardware-produced class and never runs
another argmax. Browser grayscale/resize prepares the raw transport image;
the model's UINT8-to-Q1.7 conversion is performed by hardware.

## Reusable engines and discovery

The original MAC ABI 0.1 remains at `0x44B00000`. A generic vector ABI 0.1
occupies `0x44B10000`. Both interfaces are data-only AXI-Lite peripherals on the
preserved 100 MHz clock/reset. Neither contains LeNet layer order or weights.
The driver requires matching IDs, versions and capabilities from both engines;
a MAC-only bitstream cannot advertise the complete numerical backend.

The existing DDR2, EthernetLite, PHY, interrupt index and boot image layout are
preserved. The instruction cache remains enabled and the data cache remains
disabled. Both engines use private PIO scratch and perform no asynchronous DDR
writes. Cancellation aborts both before borrowed HTTP storage is released.

## Vector register ABI

Offsets are relative to the vector base. Accesses are aligned 32-bit words.
Writes require all four byte strobes; partial/unknown/unaligned writes return
SLVERR. Configuration/input writes while busy are rejected; ABORT is accepted.
AW and W arrive independently, and B/R responses respect backpressure.

| Offset | Register | Contract |
|---|---|---|
| 0x00 | ID | `0x41494F50` (AIOP) |
| 0x04 | ABI | 1, major 0 / minor 1 |
| 0x08 | Capabilities | 15: U8 conversion, affine, MAX4, argmax |
| 0x0C | Control | START=1, CLEAR=2, ABORT=4 |
| 0x10 | Status | busy bit 0, done bit 1, error bit 2 |
| 0x14 | Opcode | U8_Q17=1, AFFINE=2, MAX4=3, ARGMAX=4 |
| 0x18 | Count | 1..1024; AFFINE/MAX4 limited to 256 |
| 0x1C | Configuration | shift bits 0..4, ReLU bit 8; remaining bits zero |
| 0x20 | Busy cycles | Last/current command's hardware counter |
| 0x24 | Error | Invalid command indicator |
| 0x28 | Argmax index | Valid after completed ARGMAX |
| 0x2C | Maximum value | Sign-extended winning INT8 |
| 0x30 | Maximum byte count | 1024 |
| 0x34 | Maximum affine/MAX4 count | 256 |
| 0x1000..0x13FF | Input, write | 256 words |
| 0x2000..0x20FF | Bias, write | 256 packed signed bytes |
| 0x3000..0x33FF | Output, read | Up to 1024 packed bytes, only declared count valid |

For U8_Q17/ARGMAX, input is a packed byte vector. AFFINE uses one INT32 input
word per output and one packed signed bias byte per output. MAX4 uses one input
word containing four signed samples per output. The CPU gathers these bytes
without numerically transforming or comparing them.

AFFINE computes `acc + bias * 2^shift`, arithmetic right shift, INT8 clamp and
optional ReLU. Its signed 40-bit intermediate covers every INT32 accumulator,
INT8 bias and supported shift 0..31 without overflow. The imported model uses
shift 7 unchanged. Scratch is not reset; callers populate every required input.
Padding bytes beyond count are unspecified and never returned as model output.

## Fixed operation counts and timing

The registered vector pipeline takes count+5 busy cycles. Model dimensions are
fixed and no operator skips work based on values. Therefore the numerical
compute time remains constant across different digits.

The six stages are operand read, preparation, wide addition, arithmetic shift,
clamp and writeback. The raw input conversion uses an exact uint8 identity:
for `p=2*k+r`, `r` in `{0,1}`, the remainder in
`127*p+127 = 255*k + 127*(r+1)-k` lies in 0..254. Therefore the original
`floor((127*p+127)/255)` equals `p>>1` for all 256 inputs. This removes a long
constant-divider path without changing any quantization parameter or result.
The test oracle retains the original formula and exhausts the complete range.

| Work | Commands | Hardware cycles |
|---|---:|---:|
| GEMM | 116 | 9,644 |
| Input conversion | 1 | 789 |
| Affine/ReLU, 4,694 outputs | 116 | 5,274 |
| MaxPool, 1,120 outputs | 5 | 1,145 |
| Argmax, 10 logits | 1 | 15 |
| Total | 239 | 16,867 |

At 100 MHz the sum is 168.67 microseconds. The API separately reports
`mac_cycles`, `operator_cycles` and their sum `accelerator_cycles`; all are
accumulated from completed hardware counter reads. Full inference latency
also includes PIO, address generation and scheduling, and can vary. No claim
of fully autonomous graph execution or DMA throughput is made.

## Verification gates

The RTL operator tests exhaust all 256 input pixels; test every shift with
signed/floor/saturation boundaries, negative pooling and argmax ties; exercise
split AXI channels, backpressure, invalid accesses and abort/restart. The
production C scheduler runs against a test-only mathematical MMIO emulator and
must match all 6,070 provided golden values and 10,000 fixed-subset logits.
Host tests additionally hold/fault either engine and verify cancellation and
reuse. API tests ensure presentation honors backend classification.

Routed timing, matched BSP/ELF, physical logits, network responsiveness and
persistent boot are separate acceptance gates. Host emulation is not a
physical accuracy measurement. Keep the previously commissioned flash image
until the replacement passes its pre-installation checks.
