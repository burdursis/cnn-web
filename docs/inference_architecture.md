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
The repository contains no validated weights, training export, or known labeled
vectors. The CPU backend deliberately does not support it. A valid request
returns AI_UNSUPPORTED / HTTP 503. No predictions or synthetic scores are returned.

`tensor-diagnostic` is a separate test-only model. It computes IEEE CRC32 and an
unsigned pixel sum over the exact uploaded bytes, outputs two uint32 values and
identifies the response as diagnostic_only. These deterministic integrity checks
are compared independently against Python zlib on host and hardware.

## Integrating validated INT8 weights

1. Supply a licensed/provenanced training/export artifact, topology, tensor
   layout, activation ranges, per-layer/per-channel quantization parameters,
   rounding/saturation rules and SHA-256 hashes. Keep a training manifest.
2. Define/validate preprocessing against mnist-u8-v1, including foreground
   polarity, centering, grayscale and byte-to-real conversion. If incompatible,
   version the preprocessing ID and update browser support deliberately.
3. Provide labeled input vectors and expected integer layer outputs, including
   zero input, extremes, saturated activations and representative digits.
   Reference Python is allowed in development; the final browser needs none.
4. Implement a tiled CPU backend with const weight arrays in DDR and bounded
   step execution. Validate INT32 overflow limits, shifts and FP32 score export.
   Do not call arbitrary unbounded library inference from RAW callbacks.
5. Compare exact quantized outputs and measured accuracy with the export tool.
   Record latency and memory footprint on target, and health responsiveness
   during inference. Only then mark MNIST available in backend supports.
6. Add FPGA execution using the versioned accelerator proposal, compare each
   supported operator bit-for-bit with CPU, and explicitly reject other graphs.

M1–M4 software work is the current implementation boundary. The accelerator
documents are a proposal; no accelerator RTL, MMIO integration or bitstream
changes are included. Hardware implementation requires a subsequent approval.
