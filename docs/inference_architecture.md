# Practical inference runtime

The dependency direction is HTTP transport → API routes → runtime/registry →
backend. HTTP knows tensor bytes, job ownership and status, not model operators
or parameters. Routes accept a model ID and optional backend name, validate
media type, then call ai_submit. Changing backend availability or adding a model
does not require route changes. Generic output tensors are serialized as JSON
numeric values; FP32 classification outputs also produce predicted_class/scores.
Registry strings are firmware constants and must be JSON-safe (no quotes,
backslashes or control characters). External model registration is not supported.

## Current supported envelope

Single input tensor and single output tensor, ranks 1–4, fixed positive shapes,
contiguous model-defined layout, no dynamic batching or strides. Transport sizes
must match descriptor product and dtype width without overflow. Per-tensor scale
must be finite/positive and zero point valid for small integer dtypes. Supported
descriptor dtypes are uint8, int8, int16, fp32, int32 and uint32. Metadata support
does not imply that a backend implements every dtype. Current limits are 4,096
input bytes and 256 output bytes. Multi-input models, arbitrary graphs, dynamic
shapes, per-channel transport quantization and model upload require a later ABI.

Each backend advertises availability, input dtype mask, max rank and byte limits,
then performs model-specific supports checks. An explicit unsupported backend
does not silently fall back. Auto selects the first compatible available backend.
The FPGA stub reports unavailable, zero capability mask and AI_UNSUPPORTED; it
never accesses MMIO because this bitstream has no accelerator.

Two static jobs move FREE → RUNNING → DONE → FREE. ai_submit borrows immutable
input and allocates aligned output within the job. Start and step must return
promptly. Main-loop ai_step advances each running job once. CPU diagnostic work
is limited to 64 bytes / 512 CRC bit steps per invocation. Network input and lwIP
timers run between work slices. A new software backend must use comparable
bounded tiles, rather than running an entire CNN inside step. Hardware start
queues commands; step polls completion or consumes an IRQ flag set by a minimal
ISR. No network/lwIP calls from backend ISRs.

Each HTTP connection owns its borrowed request bytes until completion or cancel.
On completion the API copies a serialized result before releasing the job.
On reset/error/TX cleanup it releases once. Backend cancel must synchronously
quiesce all DMA and command access before returning; callers may then reuse input
and output. The 5-second deadline calls cancel and returns AI_TIMEOUT. If future
hardware cannot quiesce within a bounded cancel call, keep buffers quarantined
and extend job lifecycle before integrating it; never free active DMA storage.
Backend terminal status likewise guarantees no further memory access.

## Honest initial models

`mnist` describes a planned 1×28×28×1 uint8 input and 1×10 fp32 score output.
At initial HTTP acceptance no weights or known labeled vectors were available.
The pinned mjao1 pretrained Q1.7 import is now audited in
`models/mnist_lenet5`, but its C/FPGA runtime integration is not implemented.
The current CPU backend deliberately does not support MNIST. A valid request
returns AI_UNSUPPORTED / HTTP 503. No predictions or synthetic scores are returned.

`tensor-diagnostic` is a separate test-only model. It computes IEEE CRC32 and an
unsigned pixel sum over the exact uploaded bytes, outputs two uint32 values and
identifies the response as diagnostic_only. These deterministic integrity checks
are compared independently against Python zlib on host and hardware.

## Integrating validated INT8 weights

The active [pretrained 64-MAC implementation plan](../hardware/accelerator/docs/implementation_plan.md)
supersedes the earlier request to supply/train a model. Use the imported memory
bytes unchanged; no training, random parameters, H5 re-export or FC scale sweep.
The 44,426 parameter bytes, test inputs and goldens have a pinned Git revision
and hash manifest. The optional upstream-function audit reproduces all digit-4
goldens and 982/1,000 bulk correctness; this is not yet our implementation's accuracy.

Next implement the bit-exact portable C reference and cooperative backend,
including floor ASR7, full-precision multi-channel sums, output-major weights,
NHWC flattening and INT8 logits. Extend generic classification postprocessing
for signed quantized tensors and explicitly replace the old planned FP32-only
output descriptor. Preserve the public raw uint8 HTTP transport.
Define the model-specific input conversion as `(127*p+127)/255` and internal
scale 1/128. Keep raw/transport scale distinct from internal quantization.
Version the preprocessing ID; do not center/crop authentic preset pixels.

After C matches all supplied goldens and the fixed bulk oracle, integrate ten
authentic labeled examples and CPU inference into the browser. Then execute all
layer MACs through the reusable 64-MAC GEMM backend, initially with CPU packing/
epilogues/pooling and honest hybrid placement. Add capability-gated floor-shift
quantization and pooling hardware next. Compare FPGA logits exactly against C
on all 1,000 fixed inputs before reporting our hardware accuracy. Follow the
plan's arena/cancellation, timing/resource and network/boot regression gates.

The working firmware remains at M1–M4. The latest requested turn is limited to
the plan and asset import/audit; no new C inference engine, browser integration,
accelerator RTL, MMIO or bitstream change is included in that turn.
