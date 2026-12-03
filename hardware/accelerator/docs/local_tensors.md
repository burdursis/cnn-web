# Direct MAC epilogue and FPGA-resident activation tensors

The activation architecture below is retained in the current
[resident-model ABI 0.2](resident_model.md). The ABI 0.1 IDs/capabilities and
181,966-cycle total below describe the earlier profile, which uploaded weights
on every image. Current firmware uploads all parameters once after reset and
adds model RAM/LOAD_B plus tag registers; consult that document for the additions.

The local-tensor profile replaces the earlier CPU-managed activation transfers.
Two 4 KiB slots live in FPGA memory. The CPU uploads raw pixels once, loads the
unchanged model weights/biases and address tables, schedules generic commands,
then reads only ten final logits. It never reads MAC C or uploads MAC A.

```mermaid
flowchart LR
    CPU[MicroBlaze: weights, descriptors and scheduling]
    RAM[Two FPGA activation slots]
    GATHER[Generic row/offset gather]
    MAC[Reusable 64-MAC array]
    AFFINE[Bias, ASR, saturation and optional ReLU]
    POOL[Strided signed max pool]
    ARGMAX[Signed argmax]
    CPU -->|raw input once| RAM
    CPU -->|weights B| MAC
    CPU -->|bias bytes and descriptors| AFFINE
    RAM --> GATHER -->|private A write port| MAC
    MAC -->|registered private C read port| AFFINE --> RAM
    RAM --> POOL --> RAM
    RAM --> ARGMAX -->|class| CPU
    RAM -->|ten final logits| CPU
```

The hardware has no LeNet weights, fixed image size, class count or CNN layer
sequencer. GATHER uses up to eight row bases and a 256-entry reduction-offset
table. The imported OIHW reduction order and NHWC activation layout are encoded
by the model adapter's descriptors. The CPU owns graph order; all numerical
model operations execute in RTL. No DMA or autonomous graph loader is claimed.

## Interfaces and compatibility

The MAC remains at `0x44B00000`, ID AI64, ABI 0.1. Its private A writer shares
one arbitrated physical write port with CPU PIO. Its C reader is registered.
While the tensor engine owns these ports, MAC scratch/config/START writes and C
reads from the CPU return SLVERR. ABORT remains accepted. The cooperative driver
aborts both engines before releasing request ownership. An on-chip write
already scheduled at the abort acceptance edge may finish; no write follows
the response. Scratch is repopulated before reuse and no DMA touches DDR.

At `0x44B10000`, the new tensor ID is `0x4149544D` (AITM), ABI 0.1, capabilities
31. This is deliberately a different identity from the legacy AIOP interface;
firmware probes both IDs and cannot use the old vector bitstream as local RAM.
The legacy vector RTL remains available for regression simulation and shares
exact numerical functions through `ai_numeric_pkg.sv`.

| Tensor offset | Meaning |
|---|---|
| 0x00 / 0x04 / 0x08 | ID / ABI / capabilities |
| 0x0C | START=1, CLEAR=2, ABORT=4 |
| 0x10 | Status: busy=1, done=2, error=4 |
| 0x14 / 0x18 / 0x1C | Opcode / element count / shift bits 0..4 and ReLU bit 8 |
| 0x20 / 0x24 | Busy cycles / error flag |
| 0x28 / 0x2C | Signed argmax index / sign-extended winning value |
| 0x30 / 0x34 / 0x38 | Source byte address / destination byte address / row stride |
| 0x3C / 0x40 / 0x44 | Bias byte base / channels / pooled output width |
| 0x48 | Activation capacity: 8,192 bytes |
| 0x80..0x9C | Eight absolute activation row bases |
| 0x1000..0x13FC | Up to 256 reduction offsets, one unsigned offset per word |
| 0x2000..0x20FC | 256 signed bias bytes packed into words |
| 0x4000..0x5FFC | Activation RAM aperture, aligned 32-bit words |

AW/W are accepted independently and responses remain stable under backpressure.
Writes require all four strobes. CPU activation accesses and descriptor writes
are rejected while busy. RAM reads have a registered response stage. Memory is
not cleared on reset; callers populate every required input. Invalid source
accesses fault before indexing RAM, rather than wrapping an address.

| Opcode | Semantics and bounds | Busy cycles |
|---|---|---:|
| 1 U8_Q17 | Exact imported conversion, count 1..4096; in-place or separate slots | 3*count |
| 2 AFFINE | Direct C read; count=M*N<=64; channel bias, floor ASR, clamp, optional ReLU; strided NHWC destination | 7*count |
| 3 POOL | Signed 2x2, stride 2; channels/output width 1..256; count<=1024; source/destination in different slots | 9*count |
| 4 ARGMAX | Signed INT8, first index wins ties, count<=4096 | 2*count |
| 5 GATHER | Local RAM[row_base[row]+offset[k]] to MAC A; M<=8,K<=256,count=M*K | 3*count + M*ceil(K/4) |

AFFINE uses a signed 40-bit intermediate for every INT32 sum plus signed INT8
bias scaled by 0..31 bits. LeNet continues to use shift 7 and hidden-layer ReLU;
its preprocessing, weights, layouts, floor rounding and saturation are unchanged.

## Cycle accounting and validation

The MAC still uses 116 commands, 281,640 MACs and 9,644 busy cycles per image.
The tensor engine uses 236 commands: one conversion, 116 gathers, 116 affine
operations, two complete pool operations and one argmax.

| Tensor work | Cycles/image |
|---|---:|
| Input conversion | 2,352 |
| Gather into A | 127,012 |
| Direct affine/ReLU | 32,858 |
| Pooling | 10,080 |
| Argmax | 20 |
| Tensor sum | 172,322 |
| MAC + tensor total | 181,966 |

At 100 MHz the hardware busy sum is 1,819.66 us. It now includes FPGA-internal
activation transfers and gather control, unlike the earlier 168.67 us numeric-
only counter coverage. It still excludes CPU weight/descriptor PIO, scheduling
and HTTP. End-to-end latency must be measured independently. Counts remain
constant for this fixed graph, without data-dependent skipping.

The host uses the production scheduler at -O2 with ASan/UBSan, substitutes only
test-only mathematical MMIO, and matches 6,070 supplied golden values plus all
10,000 fixed-subset logits. It asserts exactly 196 input-word writes, three
final-word reads, no CPU A writes and no CPU C reads per inference.

Integrated RTL replay drives both production RTL cores with the scheduler's
actual bus commands and compares all golden intermediate bytes directly in
activation RAM. Additional cases cover negative pooling, argmax ties, invalid
addresses, partial writes, busy access rejection, abort and reuse. Legacy MAC
and vector tests remain included. Host accuracy is 982/1,000; this is not a
physical FPGA accuracy result. Routing, physical latency and persistent boot
are separate acceptance gates.
