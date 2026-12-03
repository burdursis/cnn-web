# Practical inference runtime

The dependency direction is HTTP transport → API routes → runtime/registry →
backend. HTTP knows tensor bytes, job ownership and status, not model operators
or parameters. Routes accept a model ID and optional backend name, validate
media type, then call ai_submit. Changing backend availability or adding a model
does not require route changes. Generic output tensors are serialized as JSON
numeric values; FP32, INT8 and UINT8 classification outputs also produce predicted_class/scores.
The backend supplies the class; serialization never recomputes argmax.
Quantized scores are dequantized with the output tensor scale/zero point; LeNet
returns signed logits and explicitly labels their semantics.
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
The FPGA backend is compiled only when its matched XSA defines both the MAC and vector bases.
It probes ID/ABI/capabilities before supporting MNIST. Builds against preserved
non-accelerator hardware advertise MNIST unavailable and emit no MMIO probe.
A backend admission hook serializes ownership of the physical engine.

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

## Current models

`mnist` uses raw UINT8 NHWC [1,28,28,1] input and signed INT8 [1,10] Q1.7 logits.
Its preprocessing ID is `mnist-lenet5-u8-q17-v1`. The imported parameter bytes
remain unchanged. All convolution/dense MACs execute on the generic FPGA tile;
The generic local-tensor engine performs raw input conversion, bias/ASR7/saturation,
ReLU, pooling and signed argmax. MicroBlaze uploads weights/biases once on the
startup before opening HTTP and schedules requests using resident model RAM. Intermediate
activations stay in two FPGA block-RAM slots; direct private ports connect
activation gather to MAC A and MAC C to bias/ReLU. Only final logits are read. The
CPU backend supports only the separate diagnostic, so explicit `backend=cpu`
for MNIST returns 503. An older non-accelerator BSP likewise returns 503.

`tensor-diagnostic` computes IEEE CRC32 and an unsigned pixel sum over uploaded
bytes, outputs two UINT32 values and labels the response `diagnostic_only`.
It is verified independently with Python zlib on host and board.

## LeNet integration

See [AI64 bring-up](../hardware/accelerator/docs/bringup.md) and
[resident model parameters](../hardware/accelerator/docs/resident_model.md) for
the implemented ABI 0.2 PIO contract, model mapping and validation commands.
The [implementation plan](../hardware/accelerator/docs/implementation_plan.md)
records exact graph/layout/quantization and later DMA/operator stages. No
training, random parameters, H5 re-export or FC rescaling is used.

The host reference runs the same production scheduler with both MMIO engines
emulated only in the test binary. It matches all 6,070 provided intermediate
golden bytes and all 10,000 output logits for 1,000 authentic fixed inputs.
Hardware accuracy and latency must come from the separate board report.
The current report is [resident-model acceptance](../hardware/accelerator/docs/resident_model.md).
The [local-tensor report](../hardware/accelerator/docs/local_tensors_acceptance.md)
predates resident weights. The earlier
full-offload report describes the CPU-mediated activation profile.
Authentic browser presets send their raw bytes exactly; the FPGA vector engine maps
pixels with `(127*p+127)/255`. Internal/output scale is 1/128, distinct from the
raw transport descriptor's 1/255 convention. No preset crop/centering occurs.

The engine has two 4 KiB FPGA-resident activation slots and synchronous PIO cancellation;
no DMA can access released HTTP storage. Cooperative work slices are bounded.
The API reports actual MAC/vector cycle counters and `fpga-local-tensors` placement.
Adding a new model requires registry metadata and a validated lowering adapter;
it does not require replacing the tile with a fixed CNN architecture.
