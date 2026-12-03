# Proposed AXI4-Lite registers — ABI 1.1

For the implemented ABI 0.2 maps, see [AI64 MAC registers](bringup.md#register-abi-02)
and [resident model additions](resident_model.md#register-additions). The
[local-tensor operation map](local_tensors.md#interfaces-and-compatibility)
retains its offsets with the ABI/capability changes documented there.

All registers are aligned 32-bit little-endian. This register map is a proposal,
not an address implemented in the current bitstream. MMIO base remains unassigned.
Writes to RO or reserved fields return SLVERR. Command setup writes while busy
return SLVERR. Byte strobes are honored; START and RESET require full-word writes.

| Offset | Name | Access | Meaning |
|---|---|---|---|
| 0x00 | ID | RO | 0x41494343 (AICC) |
| 0x04 | ABI_VERSION | RO | major[31:16]=1, minor[15:0]=1 |
| 0x08 | CONTROL | WO | bit0 START (doorbell), bit1 SOFT_RESET; others zero |
| 0x0c | STATUS | RO | bit0 BUSY, bit1 QUIESCENT, bit2 FAULTED |
| 0x10 | IRQ_STATUS | RW1C | bit0 DONE, bit1 ERROR; latched independently of IRQ enable |
| 0x14 | IRQ_ENABLE | RW | bits0..1; interrupt is OR of enabled pending bits |
| 0x18 | ERROR_CODE | RO | 0 none; 1 ABI, 2 opcode, 3 shape, 4 address, 5 alignment, 6 quantization, 7 AXI read, 8 AXI write, 9 watchdog, 10 reserved/flags |
| 0x1c | COMPLETED_SEQ | RO | Last completed descriptor sequence, including errors |
| 0x20 | COMMAND_ADDRESS | RW | 64-byte-aligned physical descriptor address |
| 0x24 | COMMAND_BYTES | RW | Must equal 128 in ABI 1.0/1.1 |
| 0x28 | ARENA_BASE | RW | Inclusive DDR arena base, 64-byte aligned |
| 0x2c | ARENA_LIMIT | RW | Exclusive arena end, 64-byte aligned; within DDR |
| 0x30 | WATCHDOG_CYCLES | RW | Nonzero bounded execution watchdog; reject zero |
| 0x34 | CYCLES_LO | RO | Snapshotted terminal command cycle counter low |
| 0x38 | CYCLES_HI | RO | Snapshot high; stable until next terminal command |
| 0x3c | CAPABILITIES | RO | bit0 MOVE, 1 GEMM, 2 CONV2D, 3 BIAS, 4 RELU, 5 POOL_MAX, 6 POOL_AVG, 7 Q31 REQUANTIZE, 8 fused ReLU, 9 arithmetic REQUANTIZE_SHIFT |
| 0x40 | MAX_RANK | RO | <=4 |
| 0x44 | MAX_COMMAND_BYTES | RO | 128 |
| 0x48 | SCRATCHPAD_BYTES | RO | Actual scratchpad capacity |
| 0x4c | MAX_TRANSFER_BYTES | RO | <=1 MiB |
| 0x50 | MAX_GEMM_M_N | RO | M max in low16, N max in high16 |
| 0x54 | MAX_GEMM_K | RO | <=4096 |
| 0x58 | MAX_CONV_H_W | RO | H low16, W high16 |
| 0x5c | MAX_CONV_CIN_COUT | RO | Cin low16, Cout high16 |
| 0x60 | MAX_KERNEL_STRIDE | RO | kernel max low8, stride max bits8..15 |
| 0x64 | DTYPE_MASK | RO | bit0 INT8, bit1 INT32; others zero in v1 |
| 0x68 | IMPLEMENTATION_ID | RO | Reproducible build identifier, separate from ABI |
| 0x6c | MAC_COUNT | RO | Added in 1.1; target implementation is 64 INT8 MACs |
| 0x70 | TILE_M_N | RO | Added in 1.1; tile rows low16, columns high16; target 8×8 |
| 0x74 | TILE_K | RO | Added in 1.1; target maximum K scratch tile=128 |
| 0x78..0xfc | RESERVED | — | Reads zero; writes fail |

After reset: no pending IRQ, IRQ_ENABLE=0, BUSY=0, QUIESCENT=1. Start snapshots
configuration and descriptor, checks ABI/capabilities/bounds, then runs exactly
one command. Start while busy fails; descriptors cannot be mutated while owned
by the engine. Terminal state publishes ERROR_CODE, COMPLETED_SEQ, cycle snapshot,
and raises DONE or ERROR only after write responses drain. CPU reads status even
if the interrupt arrives late or is lost. Clear IRQ_STATUS before new START.

Soft reset stops issuing transactions and drains outstanding reads/writes before
QUIESCENT=1. It does not assert that an in-flight DDR write was undone. If a bus
slave never completes, QUIESCENT must stay zero; escalate to platform reset and
keep affected buffers quarantined. Never claim a bounded software cancel can
force a permanently stalled AXI slave to complete. A faulted engine rejects new
START until reset and quiescence. The CPU must not release DMA buffers based on
timeout alone.

Discovery: validate ID, require supported ABI major, inspect minor and command
size, then capabilities and per-op limits before registering the FPGA backend.
Older software ignores only documented additive minor fields; unknown mandatory
flags/opcodes fail. No ABI 1.1 backend is implemented in the current XSA; the
running MNIST backend uses the separate AI64/AITM ABI 0.2 interfaces.

ABI 1.1 is an additive proposal: command size stays 128, opcode 8 retains Q31
nearest rounding, and opcode 9 explicitly selects floor-shift quantization.
Do not infer operator support from MAC_COUNT or the ABI minor version; capability
bits remain authoritative. The first demo can expose GEMM with CPU epilogues,
then advertise shift/pool operations as each is validated. No register base or
hardware address is allocated by this document.
