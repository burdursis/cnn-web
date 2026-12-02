# Proposed command descriptor — ABI 1.1

Descriptors are exactly 128 bytes, 64-byte aligned, little-endian scalar fields.
Specify offsets and encode/decode explicitly; never DMA a compiler-dependent C
struct or a pointer. All physical addresses are 32-bit. A command is immutable
from START until terminal/quiescent completion. v1 uses one descriptor per
doorbell, with no ring or descriptor chaining. The CPU schedules graphs.

| Offset | Field | Encoding |
|---|---|---|
| 0x00 | magic | u32 0x31434941 (bytes AIC1) |
| 0x04 | version | u16 major=1, u16 minor=1; compatible v1.0 commands retain their old semantics |
| 0x08 | bytes | u32=128 |
| 0x0c | opcode | u16: 1 MOVE, 2 GEMM, 3 CONV2D, 4 BIAS, 5 RELU, 6 POOL_MAX, 7 POOL_AVG, 8 REQUANTIZE, 9 REQUANTIZE_SHIFT; u16 flags |
| 0x10 | sequence | u32 CPU-chosen identifier, including zero; completion echoes it |
| 0x14 | src0 | u32 physical input A / activation / data |
| 0x18 | src1 | u32 physical weight B / channel bias; zero if unused |
| 0x1c | dst | u32 physical output |
| 0x20 | src0_bytes | u32 full accessible source range |
| 0x24 | src1_bytes | u32 full accessible second source range, zero if unused |
| 0x28 | dst_bytes | u32 output capacity |
| 0x2c | dimensions[0] | u32; interpretation below |
| 0x30 | dimensions[1] | u32 |
| 0x34 | dimensions[2] | u32 |
| 0x38 | dimensions[3] | u32 |
| 0x3c | parameters[0] | u32; interpretation below |
| 0x40 | parameters[1] | u32 |
| 0x44 | parameters[2] | u32 |
| 0x48 | parameters[3] | u32 |
| 0x4c | multiplier | i32 positive Q31 for REQUANTIZE |
| 0x50 | right_shift | u32 0..31, for REQUANTIZE or REQUANTIZE_SHIFT; otherwise zero |
| 0x54 | output_zero_point | i32 -128..127 for INT8 |
| 0x58 | clamp_min | i32 within output dtype range |
| 0x5c | clamp_max | i32 >= clamp_min, within output dtype range |
| 0x60 | input_dtype | u32: 1 INT8, 2 INT32 |
| 0x64 | output_dtype | u32: 1 INT8, 2 INT32 |
| 0x68..0x7f | reserved[6] | All zero |

Flags: bit0 enables fused ReLU **only for REQUANTIZE/REQUANTIZE_SHIFT when advertised**. All other
flags fail; opcodes that do not use it require flags=0. Unused dimensions,
parameters, addresses and quantization fields must be zero, except explicit
clamp bounds for operations using them. Descriptors have no optional implicit
strides: tensors are contiguous in the specified layout. src/dst ranges must
not overlap, even for operations that could theoretically run in-place. All
buffers require 8-byte base alignment; INT32 arrays also require a multiple-of-4
length. Tail byte lanes use AXI WSTRB and may not overwrite capacity guards.

## Operation encoding

| Opcode | dimensions[0..3] | parameters[0..3] | Bytes / output |
|---|---|---|---|
| MOVE | length,0,0,0 | all zero | src0/dst >= length, src1=0; dtype INT8→INT8 (byte copy) |
| GEMM | M,N,K,0 | all zero | A M×K INT8, B K×N INT8, dst M×N INT32 |
| CONV2D | H,W,Cin,Cout | KH,KW, packed stride, packed pad | activation H×W×Cin INT8, weights KH×KW×Cin×Cout INT8; output Ho×Wo×Cout INT32 |
| BIAS | element_count,channels,0,0 | all zero | INT32 src0 plus channels INT32 src1; count multiple of channels; INT32 dst |
| RELU | element_count,0,0,0 | all zero | Same dtype input/output; clamp INT32 at 0, INT8 at output_zero_point |
| POOL_MAX / AVG | H,W,C,0 | KH,KW, packed stride,0 | NHWC INT8, no pad; dst Ho×Wo×C INT8 |
| REQUANTIZE | element_count,0,0,0 | all zero | INT32 src0 → INT8 dst; uses Q31 multiplier, shift, zero point, clamp |
| REQUANTIZE_SHIFT | element_count,0,0,0 | all zero | INT32 src0 → INT8 dst; arithmetic shift (floor), zero point, clamp; multiplier=0 |

Packed stride: sh in bits0..7, sw in bits8..15, high16 zero. Packed pads: top,
bottom,left,right in successive 8-bit lanes. H/W/C bounds are in architecture.md.
For BIAS/RELU/REQUANTIZE/REQUANTIZE_SHIFT, accessible tensor bytes are additionally capped at 1 MiB
and must equal the dtype-width product; bytes capacities may be larger but
execution touches only the shape-derived range. MOVE length is 1..1 MiB.

GEMM/Conv accumulate exact signed products in INT32; symmetric zero points are
required and all requantization fields are zero. BIAS uses saturating INT32 add.
RELU requires clamp_min/max equal the dtype range and applies max(zero_point,x)
for INT8; INT32 requires output_zero_point=0. POOL_MAX compares signed INT8.
POOL_AVG sums in INT32, divides by KH×KW with nearest rounding, ties away from
zero, and saturates to INT8. Integer average's common quantization zero point
is preserved; tensors must use the same quantization on input/output.

REQUANTIZE is fully specified by signed 64-bit reference arithmetic:

```text
p = int64(x) * multiplier                     # multiplier in 1..INT32_MAX
s = 31 + right_shift                         # 31..62
r = sign(p) * ((abs(p) + (1 << (s-1))) >> s)  # nearest, ties away from zero
y = r + output_zero_point
y = max(y, output_zero_point) if fused_relu else y
out = min(clamp_max, max(clamp_min, y))        # clamp range contained in INT8
```

abs(p) fits unsigned64 for the defined INT32 inputs/multiplier. Hardware may
implement equivalent split multiply/shift, but rounding must match exactly.
Negative shifts, per-channel multipliers, nonzero MAC operand zero points and
unsupported pooling modes return explicit errors in v1. Per-channel model
weights can be lowered to multiple commands only when the model adapter verifies
the resulting arithmetic; otherwise reject. A future minor ABI can add a
capability-gated quantization table with a separately versioned format.

## Additive ABI 1.1 arithmetic-shift mode

Opcode 9 requires capability bit 9. Opcode 8 and all existing ABI 1.0 rounding
rules above remain unchanged. Software must explicitly request the appropriate
operation; the engine may not silently substitute one rounding rule for another.
REQUANTIZE_SHIFT uses src0 INT32, src1=0/src1_bytes=0, dst INT8, multiplier=0,
right_shift in 0..31, and the existing output zero point/clamp fields:

```text
r = floor(int64(x) / (1 << right_shift))
y = r + output_zero_point
y = max(y, output_zero_point) if fused_relu else y
out = min(clamp_max, max(clamp_min, y))
```

This is RTL signed arithmetic shift, including negative inputs; there is no
rounding addition. For imported LeNet, right_shift=7, zero_point=0, clamp
[-128,127] or [0,127] for fused hidden-layer ReLU. Bias is added once in INT32
as the original signed Q1.7 byte times 128 before this operation. Never shift
each K tile or Conv2 input-channel subtotal. The parameter bytes already contain
the original FC export scaling; no additional division by 2 is performed.

The first 64-MAC demo may advertise GEMM only and perform this exact epilogue
on CPU, reporting hybrid execution. Only advertise bit 9 after the corresponding
generic hardware operation has passed reference tests. No accelerator exists
in the current production bitstream.

Completion is in registers, not a shared descriptor writeback. CPU observes
matching sequence plus terminal status/IRQ and QUIESCENT. Sequence numbers can
wrap; only one outstanding command makes comparison unambiguous. Test every
descriptor field, reserved byte, alignment, shape-product overflow, address
wrap, output guard, rounding tie and reset/cancellation ownership transition.
