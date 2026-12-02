# Bounded neural accelerator proposal — ABI 1.1

**Design only. No accelerator RTL or hardware support is implemented.** A later
approval/build must assign addresses, wire interrupts, measure resources and
validate timing. Existing Ethernet/DDR/QSPI connections must be preserved.

The [implementation plan](implementation_plan.md) now targets the pinned
pretrained LeNet-5 import and **64 INT8 MACs**. Asset import and audit are complete;
C reference, runtime/UI integration and accelerator implementation remain future
milestones. No training or parameter rescaling is planned.

## Data path and integration

Propose one AXI4-Lite control slave, one 32-bit-address/64-bit-data AXI4 master
through the existing DDR SmartConnect, and one level completion/error interrupt
to a reviewed extension of the AXI INTC. The control base is unassigned; software
must discover it from a new XSA, never probe an invented address. DDR physical
addresses remain 0x80000000–0x87ffffff. The accelerator accepts only a designated
DDR arena programmed by the CPU, not BRAM, MMIO or flash addresses. Its master
must revalidate every calculated burst against that arena and reject overflow.

CPU owns HTTP, model registry and graph scheduling. A model adapter lowers a
validated static topology into bounded operator commands. The engine executes
one command at a time. Unsupported operator/shape/dtype returns a defined error;
CPU may explicitly lower to its own supported operator, otherwise the model is
unavailable. No arbitrary graph interpreter or model-specific top-level RTL.

An initial 8×8 array of **64 signed INT8 MACs** with INT32 accumulators is a
starting resource budget, not a utilization/timing claim. GEMM tiles (M<=8,N<=8,K<=128)
reuse a MAC array, double-buffered activation/weight tiles and banked accumulator
scratchpad. Sequential K tiles preserve accumulation before requantization.
Conv2D uses line/tile buffers or bounded implicit-im2col address generation;
do not materialize a full im2col tensor in BRAM. A later convolution path can
reuse the same MAC lanes. Bias/ReLU/requantization are separate operations or
an explicitly advertised fused epilogue with identical arithmetic semantics.

Provisional total accelerator budget: 64 MAC DSPs, <=80 DSP48E1 including
epilogues/control, <=24 BRAM36 and <=15k LUT;
reserve the rest for MicroBlaze/local memory, MIG, interconnect, Ethernet and
timing margin. The XC7A100T nominal limits are 240 DSP48E1, 135 BRAM36, 63,400
LUT and 126,800 FF. Confirm remaining availability using the actual integrated
post-synthesis report; do not sum only nominal IP estimates. BRAM scratchpad
target is <=64 KiB including ping-pong tiles and command staging. Performance
and achievable frequency must be measured after implementation.

AXI bursts are INCR, <=16 beats, aligned to 8 bytes, split at 4 KiB boundaries.
Handle backpressure on every channel; do not assume AXI reads complete in order
across different IDs. First implementation uses a single ID and bounded
outstanding count. Drain all writes and check BRESP before signaling completion.
On RRESP/BRESP error stop issuing traffic, drain outstanding transactions and
report a terminal fault. A watchdog aborts new work and enters an error state;
buffer reuse waits for a quiescent engine. Do not stall Ethernet CPU access
indefinitely: limit outstanding bursts and assess contention with active HTTP.

## Supported envelope and stages

Capability bits are authoritative. ABI compatibility does not imply operator
availability. The first hardware demo implements generic GEMM with CPU model
lowering/epilogues/pooling and honestly reports hybrid placement. Seven bounded
GEMM commands cover all five LeNet MAC layers; Conv1's 576 rows are split into
256+256+64 to retain the existing M limit. The next stage adds bias, ReLU,
max-pool and ABI 1.1 REQUANTIZE_SHIFT. MOVE, Q31 REQUANTIZE and a generic Conv2D
frontend are independently capability-gated; absent operations fail explicitly.
Later models must fit the same bounds
or be rejected. No grouped/depthwise conv, dilation, arbitrary rank or floating
point is promised in ABI 1.1.

| Operator | Proposed ABI 1.1 bounds / semantics |
|---|---|
| GEMM | M,N 1..256; K 1..4096; row-major A[M,K], B[K,N], C[M,N]; INT8×INT8→INT32 |
| Conv2D | NHWC, N=1; H/W 1..256; Cin/Cout 1..64; KH/KW 1..7; stride 1..2; pads 0..6; dilation=1; groups=1; HWIO weights; INT32 output |
| Bias | INT32 tensor plus INT32 channel bias; last-axis channels 1..256 |
| ReLU | INT8 or INT32; quantized INT8 clamp to output zero point (not always literal zero) |
| Pool | NHWC N=1; max/average 2×2 or 3×3, strides 1..2; no padding; INT8 |
| Requantize | INT32→INT8, per-tensor Q31 multiplier/shift and output zero point; optional ReLU flag |
| Requantize shift | INT32→INT8, arithmetic right shift 0..31 (floor), no rounding increment; optional ReLU; LeNet uses shift 7 |
| Move | Contiguous nonoverlapping DDR regions, 1..1 MiB; exact byte copy |

These bounds need not be fully implemented initially: per-op capability records
may advertise smaller maxima. Output dimension is floor((input+pad_before+
pad_after-kernel)/stride)+1 and must be positive and <=256. Tensor byte products,
address+length, strides and accumulator bounds must be checked before execution.
For symmetric INT8 dot products, K<=4096 bounds raw sum magnitude by
4096×128×128=67,108,864. Arbitrary INT32 bias/accumulation can still overflow:
the reference contract uses saturating signed INT32 add for BIAS and validates
graph accumulator ranges. GEMM/Conv use symmetric weights and activations
(zero points 0) in the first implementation. CPU explicitly transforms incoming
uint8 using validated layer quantization; no hidden subtraction in the MAC.

The imported LeNet weights are Q1.7 and remain bit-identical. Its input maps raw
uint8 to 0..127 using `(127*p+127)/255`; accumulation adds signed bias times 128,
then shifts by 7 and saturates once. Original export-time FC division by 2 is
already baked into the files and must not be applied again. The Q31 nearest-
rounding opcode is retained for other models; it cannot substitute for ASR7.
See the implementation plan for OIHW/OI packing, NHWC flattening, golden-file
layout and overflow equivalence with the source's 24/27-bit arithmetic.

## Coherency, ownership and test gates

Current MicroBlaze caches are disabled and EthernetLite uses MMIO copies. Future
cache-enabled systems must allocate descriptors/buffers aligned to the actual
cache line and prevent unrelated data sharing output cache lines. Before submit:
flush descriptors, activations and weights, flush/invalidate output, then a
MicroBlaze memory barrier before doorbell. After completion and AXI write drain:
memory barrier, invalidate completion/output ranges, then read. Volatile alone
is not coherency. Xil_DCacheFlushRange/InvalidateRange or uncached mappings must
be selected for the actual new platform. Keep CPU and FPGA buffer ownership
exclusive until cancellation has quiesced all bus activity.

Start with single-command CPU polling. A minimal IRQ ISR reads pending bits,
records completion sequence, clears W1C bits and returns; runtime step handles
results outside the ISR. Polling remains the recovery path for lost IRQs.

Acceptance requires deterministic C/Python reference tests for every advertised
opcode, signed extremes, zero points, rounding ties, saturation, odd sizes,
partial tiles, border padding, unsupported modes, out-of-range addresses,
descriptor corruption, AXI stalls/errors, reset while active and watchdog.
Compare exact integer layer outputs against validated MNIST vectors, then run
concurrent browser/ping tests under DDR contention. Record latency, effective
DDR bandwidth, DSP/BRAM/LUT, timing slack and maximum network service gap.
