# Pretrained LeNet-5 on a reusable 64-MAC accelerator

Updated 3 December 2026. The [local-tensor profile](local_tensors.md) now
connects MAC C directly to bias/ReLU and keeps all intermediate activations
in FPGA block RAM. It preserves the imported model and generic MAC core.

The current implementation additionally uses [resident model ABI 0.2](resident_model.md):
weights/biases load once during startup before HTTP, jobs upload none, and 31 hardware
LOAD_B commands bring the counted total to 204,086 cycles. ABI 0.1 and numeric
totals in the historical planning sections below refer to earlier profiles.

The initial plan/import audit is complete. The user
then requested direct FPGA execution. A generic 64-MAC PIO core, cooperative
MicroBlaze adapter, signed-logit API and authentic browser presets are now
implemented. See [current bring-up interface and validation](bringup.md).
The baseline boot/HTTP build remains available; accelerator hardware has its own
isolated build and matched BSP. Hardware acceptance is recorded separately from
the host numerical audit.

The fastest-demo sequence now uses a **host-only C/MMIO reference**, then actual
complete numerical FPGA execution using the generic MAC and vector engines. A production CPU CNN fallback is deferred.
The **implemented ABI is 0.1 PIO**, with M,N<=8 and K<=256. The DMA/descriptor
ABI 1.1, seven-command lowering and memory plan below remain future proposals;
they are not the implemented register contract. PIO uses 116 tile invocations
and 9,644 MAC cycles/image, including operand pipeline cycles. The vector
engine adds 7,223 cycles, totaling 16,867 numerical cycles (168.67 us at 100 MHz).
See [full operator offload](full_offload.md) for the implemented second engine.

## Fixed source and rules

Use [mjao1/cnn-fpga, commit d06a9b88ec563976aa9b6176f3589d1081f03b4f](https://github.com/mjao1/cnn-fpga/tree/d06a9b88ec563976aa9b6176f3589d1081f03b4f).
The ten `weights_mem/*.mem` files are the authoritative deployed parameters.
Import them byte-for-byte; do not train, create random weights, regenerate them
from H5, sweep FC scales or select new accuracy samples. The export-time
`FC_SCALE_FACTOR=2.0` is **already included in the FC memory bytes**. Applying it
again would change the model. `quantization_info.txt` reports the original
floating weight ranges, not the ranges of all scaled, exported FC bytes.

The import contains 44,190 weight bytes and 236 bias bytes (44,426 total), eight
golden files, ten labeled raw/quantized examples, the existing 1,000 bulk inputs,
the upstream NumPy accuracy script. The original README is linked/hashed in the
manifest. See
[manifest](../../../models/mnist_lenet5/manifest.json) for file/payload hashes and
[asset audit](../../../models/mnist_lenet5/audit_report.json) for executed results.
Original RTL, bitstream, training scripts and H5 are not copied into our design.
The manifest records relevant source URLs/hashes; the ignored upstream checkout
can be used as a simulation oracle. No upstream license file was present at this
revision; retain attribution and do not assign these assets a new license.

## Exact deployed graph

This is the upstream LeNet-5 variant, not a substitution with historical tanh,
average pooling, padded 32×32 inputs or a different 400-element flatten layer.

| Stage | Input → output, NHWC without batch shown | Parameters | MACs |
|---|---|---|---:|
| Conv1 + ReLU | 28×28×1 → 24×24×6 | valid 5×5, stride 1; 150 W + 6 b | 86,400 |
| MaxPool1 | 24×24×6 → 12×12×6 | 2×2, stride 2, no padding | 0 |
| Conv2 + ReLU | 12×12×6 → 8×8×16 | valid 5×5, stride 1; 2,400 W + 16 b | 153,600 |
| MaxPool2 | 8×8×16 → 4×4×16 | 2×2, stride 2, no padding | 0 |
| Flatten | 4×4×16 → 256 | channel-minor: `(y*4+x)*16+c` | 0 |
| FC1 + ReLU | 256 → 120 | 30,720 W + 120 b | 30,720 |
| FC2 + ReLU | 120 → 84 | 10,080 W + 84 b | 10,080 |
| FC3 | 84 → 10 | 840 W + 10 b; **no ReLU or softmax** | 840 |
| Signed argmax | 10 signed logits → digit | strict `>`; first/lowest index wins ties | 0 |
| Total | | 44,426 parameter bytes | **281,640** |

All parameter and internal activation bytes are two's-complement INT8 Q1.7:
real value = signed byte / 128, zero point 0. Hidden outputs are nonnegative
after ReLU; FC3 remains signed. The ten outputs are saturated quantized logits,
not probabilities or calibrated confidence.

Convolution is valid cross-correlation with no kernel reversal. There is no
dropout or dataset mean/std standardization in the deployed inference graph.

**Weight file layouts:** convolution is OIHW,
`W[(((oc*Cin+ic)*KH+kh)*KW+kw)]`; dense is output-major OI,
`W[oc*input_features+input_index]`. Golden convolution/pool files are CHW,
`golden[c*H*W+y*W+x]`, although live tensors and flattened vectors are NHWC.
Every comparator must account for that storage permutation explicitly.

## Arithmetic contract and preprocessing

For each convolution/dense output:

```text
acc = sum(int32(input_q) * int32(weight_q)) + int32(bias_q) * 128
shifted = floor(acc / 128)                 # RTL signed >>> 7
q = min(127, max(-128, shifted))
hidden = max(0, q)                         # Conv1/2 and FC1/2 only
```

There is no round-to-nearest increment on inference accumulators. Negative
shift results round toward negative infinity, not toward zero. Conv2 sums all
six channels in full precision, adds bias once, then shifts/saturates once.
Do not shift or saturate each input-channel subtotal or K tile.

The source uses 24-bit Conv1/per-channel Conv2/FC accumulators, 25-bit pair sums
and a 27-bit Conv2 final sum. INT32 is equivalent for this model: even with
worst-case full INT8 operands, the largest FC sum is bounded by
`256*16384+16384 = 4,210,688 < 2^23`, and Conv2's 150 products plus bias fit its
wider sum. Keep overflow proofs and tests; do not infer that arbitrary future
shapes have the same 24-bit equivalence. C must avoid negative left-shift UB
(multiply bias by 128) and implement floor division portably. Examples:
`-1 >>> 7 = -1`, `-128 >>> 7 = -1`, `-129 >>> 7 = -2`.

**Input conversion:** upstream scripts use float32 gray/255, NumPy nearest-even
`round(normalized*127)`, clip 0..127. Exhaustively check all 256 byte inputs.
For uint8 pixels this is exactly `(127*pixel+127)/255` with integer division;
none of these rational values is an exact half tie. This is **127**, not 128,
and is distinct from inference's arithmetic shift rounding.

Preserve the public HTTP transport: 784 raw grayscale uint8 bytes, white ink on
black, row-major 28×28. The model adapter alone converts raw pixels to Q1.7.
Version metadata as `mnist-lenet5-u8-q17-v1`, explicitly listing both raw image
transport and internal INT8 scale 1/128. Do not silently reuse the current
`mnist-u8-v1` centering contract or its descriptor scale as the internal scale.

For authentic 28×28 presets, bypass resize, inversion, cropping and centering:
send the imported raw `.txt` pixel bytes exactly. The upstream dataset pipeline
does not perform our current bounding-box/center-of-mass transform. Preserve a
pixel-exact 28×28 upload path; define and label separate grayscale/resize/polarity
handling for other uploaded images. Drawing normalization may remain an explicit
UI convenience, but must not change preset/test input bytes or be described as
part of the original training preprocessing. Preview the exact raw bytes sent
and, when needed, their Q1.7 conversion.

## Initial import audit

`tools/mnist_assets.py` checked all 1,041 copied files against the pinned Git
objects and recorded SHA-256 for source files and parsed memory bytes. All ten
raw examples reproduce their source Q1.7 files. Independently downloaded
**test-set-only** IDX files match TensorFlow Datasets' published SHA-256 values.
All ten raw examples and all 1,000 bulk quantized images match actual MNIST test
images with the supplied labels; none had an ambiguous quantized-image match.

Running only the upstream NumPy arithmetic functions with parameters read from
the imported `.mem` files produced **0 mismatches across all 6,070 provided
golden values** for digit 4. Final signed logits:
`[-82,-38,-38,-109,127,-67,-39,-31,-30,34]`, predicted class 4.
All 256 possible raw input values also matched the float32 input quantizer.
The same upstream-function audit produced **982/1,000**, per digit
`[99,98,100,99,97,97,97,97,99,99]`, on the pinned bulk inputs.

This verifies import consistency. It is **not** a measurement of our C
engine or FPGA; their later verification is recorded in [bring-up](bringup.md). No new RTL simulation, hardware inference, or 10,000-image model
accuracy result is claimed. NumPy was available; TensorFlow, h5py, Icarus and
Verilator were not installed and were not required for this audit. Vivado xsim
or a separately provisioned simulator can run the upstream RTL oracle later.

## Original milestones and subsequent demo adjustment

| Milestone | Concrete work | Exit gate |
|---|---|---|
| P0 — freeze/import/audit | Exact source assets, hash manifest, authenticity and upstream numeric audit | **Complete in this turn**; runtime/board unchanged |
| P1 — bit-exact C reference | Portable integer Conv/GEMM, ASR7, saturation, ReLU, max-pool, NHWC flatten and signed argmax; load only imported bytes | All 6,070 golden bytes exact; all 10,000 bulk logits byte-equal to the upstream numerical oracle; 1,000 predictions/confusion matrix measured by **our C**; compare original RTL digit-4/full-pipeline trace and representative cases |
| P2 — usable CPU baseline | Cooperative MicroBlaze CPU backend, metadata/postprocessor, ten authentic UI presets, model-aware input conversion | Host/target C identical; 784-byte preset transfers verified; genuine digit/logit results; existing HTTP/boot tests and concurrent ping/health pass |
| P3 — reusable 64-MAC core | 8×8 signed INT8 outer-product GEMM array with INT32 state, masked tails, tiled K; no CNN layer FSM | Deterministic operator fixtures, extremes, odd M/N/K, K-tile accumulation, output guards and stalls match C; imported model weights stay unchanged |
| P4 — AXI/DDR integration | AXI-Lite descriptors/status/capabilities, bounded AXI master, backend-owned arenas, new matched XSA/bit/ELF build | Exact target operator results, ID/capability checks, error/deadline/cancel quiescence, successful implementation/timing/resource reports; original network/boot regression passes |
| P5 — first end-to-end hardware demo | Execute all five layers' MAC work through generic GEMM; CPU initially packs tensors and performs bias/ASR7/ReLU/pooling | Browser draw/upload/presets yield real results; FPGA and C all 10 logits match on the fixed 1,000 inputs; FPGA accuracy measured separately; health remains responsive; report hybrid placement honestly |
| P6 — efficient operator offload | Capability-gated ASR requantization, bias, ReLU, max-pool; optional generic Conv2D frontend and later GEMV optimization | Each new operation is bit-exact and resource/timing checked; rerun all model/network tests; no model-specific top-level architecture |

The original P1/P2 sequence would establish a software fallback and oracle;
the subsequent direct-FPGA request defers the production CPU CNN backend.
P3–P5 use PIO first, with the host MMIO emulator as the numerical oracle. The later all-operator request adds P6 numerical operations through a separate
generic vector engine, including input conversion and argmax. DMA and further
throughput work remain deferred. Do not delay the
first correct demo for softmax, new training, arbitrary graph import or a fully
general compiler. Do not describe the P5 hybrid execution as all-operator RTL.

## 64-MAC mapping and memory plan

Use **64 INT8 MACs**, arranged as an 8×8 outer-product tile. One cycle broadcasts
eight A bytes across rows and eight B bytes down columns, updating 64 INT32
accumulators. Configurable M/N/K and masked tail rows/columns keep this reusable.
Start with K tiles of at most 128; double-buffer A/B tiles, retain INT32 partial
C across K tiles, and apply quantization only after complete reduction.

Keep the existing ABI's GEMM `M,N<=256`, `K<=4096` bounds. CPU model lowering
initially materializes bounded im2col matrices in **DDR**, not a full im2col in
BRAM. Each row corresponds to one output spatial position and K runs in
`ic,kh,kw` order. Offline lossless packing converts OIHW/OI files into compact
row-major `B[K,N]` arrays; prove every coordinate/value against the original
files and hash the packed payload. Packing is a permutation, never requantization.

| Layer | GEMM A[M,K] × B[K,N] | Commands |
|---|---|---:|
| Conv1 | M=576,K=25,N=6; split rows 256+256+64 | 3 |
| Conv2 | M=64,K=150,N=16 | 1 |
| FC1 | M=1,K=256,N=120 | 1 |
| FC2 | M=1,K=120,N=84 | 1 |
| FC3 | M=1,K=84,N=10 | 1 |

Thus seven generic GEMM commands perform all 281,640 model MACs. Compact tensor
row strides may be unaligned even with aligned base addresses; the DMA/staging
logic must handle straddling words and mask tails without modifying coefficients.
Pad **scratch tiles only** with mathematical zeros, never change logical shapes.
Bias bytes are sign-extended and multiplied by 128 once in the epilogue.

A 32 KiB per-job DDR arena can hold 16 KiB im2col (largest 14,400 bytes), 8 KiB
INT32 C scratch (largest split result 6,144 bytes), and two 4 KiB activation
buffers (largest activation 3,456 bytes). Reserve descriptors/control separately,
and share immutable aligned parameter storage of under 48 KiB. Keep job arenas
separate for the runtime's two slots; the single hardware engine serializes
commands and reports busy, without sharing mutable tensors between requests.

The existing bootloader, vectors and DDR image header remain unchanged. Add the
accelerator after constructing/validating the working boot design, in a separate
build tree; retain its known-good bit/XSA/ELF for rollback. Add an AXI master to
the existing MIG fabric and a new control slave at an address allocated by the
new BD/XSA. Preserve EthernetLite's base and interrupt index, UART/QSPI/GPIO,
DDR range, PHY/clock constraints and 100 MHz clock. Append accelerator IRQ as a
new controller input without renumbering Ethernet. First bring-up may poll the
completion registers; IRQ support follows once the same polling path works.

Provisional accelerator budget: **64 MAC DSPs**, <=80 DSP48E1 total including
future epilogues, <=24 BRAM36 and <=15k LUT. These replace the old eight-lane/
32-DSP proposal; they are design budgets, not implementation results. Audit the
actual integrated boot design's remaining resources before synthesis. Model
weights live in DDR; do not replicate all weights/FC memories like the source.

The arithmetic lower bound is ceil(281640/64)=4,401 cycles. The straightforward
8×8 mapping above needs approximately **9,528 product-accumulation cycles** before
DMA, tiling control, pipeline and CPU work: FC's M=1 leaves rows idle. Neither
number is an end-to-end latency claim. Record actual MAC utilization, DMA bytes,
CPU packing/epilogue time, full inference latency and network service gaps.
An optional generic GEMV/reduction mode can improve dense utilization later.

## ABI, runtime and UI integration

Update the proposal to **ABI 1.1** with additive generic opcode
`REQUANTIZE_SHIFT` and capability bit 9. It implements arithmetic right shift by
a configurable 0..31 and saturating INT8 output, optionally fused with ReLU.
The LeNet profile requests shift=7. Keep ABI 1.0's existing Q31 nearest-rounding
opcode unchanged; never reinterpret it as this model's floor shift. Register
discovery reports 64 MACs and tile limits. Unsupported opcode/profile fails
explicitly. See command_abi.md and register_map.md.

Retain the HTTP routes and registry/backend boundary. Add a static model adapter
and model manifest, not LeNet conditionals in HTTP parsing. Public input remains
784 uint8 bytes; final output becomes 10 INT8 Q1.7 logits. Extend the generic
classification postprocessor to signed quantized tensors so predicted_class and
scores (dequantized logits, not softmax) can accompany the raw `values` tensor.
Report `score_semantics: quantized_logits` and show signed values/bars in the UI
without probability percentages. Hardware-backend metadata must identify CPU
epilogues/pooling when hybrid placement is in use.
Version metadata and output schema intentionally; retain tensor-diagnostic.
CPU and FPGA select the **same parameter hash/preprocessing profile**. Explicit
`backend=fpga` must fail while hardware is absent, incompatible or quarantined;
it must not quietly run CPU MACs and report FPGA execution.

Software slices must be bounded (initially <=256 MACs per step, then measure).
Never run the whole CNN, wait for DMA or print per-inference logs inside RAW
callbacks. Preserve the current timer model and four HTTP connection slots.
The 5-second job limit is a starting bound: measure CPU/hardware time and make
any required change explicit instead of hiding a blocking inference call.

DMA may access only aligned **backend-owned** buffers in the configured DDR
arena, never borrowed HTTP bodies or reusable job output storage. Cancellation
must detach the job, request abort and quarantine backend storage until hardware
is quiescent and all outstanding writes drain. A late completion must not target
a reused job. Define the driver service/cancel ownership path before enabling
FPGA selection; do not busy-wait for a wedged AXI slave or free active DMA memory.
Caches remain disabled for first bring-up; implement documented flush/barrier/
invalidate rules before enabling caches. Verify the new matched hardware/XSA.

Embed the ten authentic raw examples with their ground-truth labels. Their
official MNIST test indices for digits 0..9 are `[3,2,1,18,4,8,11,0,61,7]`.
Keep expected label separate from predicted digit, show wrong predictions honestly,
and never choose examples based on predicted correctness. A packed/base64 payload
is about 10.5 KiB for all ten raw images, fitting the current 32 KiB web budget
with the existing ~15 KiB assets; check the final generated size. No runtime
download, CDN, Node or Python dependency is added to the device/browser.

## Verification and reporting gates

1. Freeze all hashes and exhaustively verify uint8→Q1.7 conversion. Compare C
   layer traces with all supplied goldens using the correct CHW/NHWC mapping.
2. Compare C against the upstream numeric oracle for all 1,000 inputs and all
   10,000 signed logit bytes. Use the upstream RTL as an independent oracle,
   beginning with the complete digit-4 golden test and then a fixed per-class
   set/full bulk run; archive logs, timeouts, unknown values and failures.
   Do not edit the model or regenerate expected files to silence a mismatch.
3. Test generic accelerator arithmetic with signed extremes, ASR negatives,
   saturation boundaries, nonmultiple-of-8 dimensions, N=6/10/84/120, K=25/84/
   120/150/256, multi-K tiles and channel aggregation before saturation.
4. Test AXI stalls/errors, 4 KiB boundary splitting, guards, alignment, descriptor
   validation, lost IRQ, reset/timeout/cancel, stale completion and arena isolation.
5. On the FPGA, compare every class logit against the validated C implementation
   for every fixed bulk input. Report CPU and FPGA confusion matrices separately,
   test count, exact source revision/hash and label provenance. Only call 98.2%
   **our measured accuracy** when that particular implementation executes and
   reproduces 982/1,000. This balanced subset is not the full 10,000-image test set.
6. Rerun existing boot/HTTP/real-lwIP/browser tests, 100+ requests, concurrent
   ping/health during execution, disconnect/cancel and DDR stress. Confirm real
   MAC hardware is used when FPGA is selected. Record build/timing/utilization
   and matched XSA/ELF/bit hashes. Load SRAM/DDR first; provision QSPI only as a
   separate explicit deployment operation after regression and image checks.

### Reproduce the completed import audit

```sh
# A pinned checkout is needed only to repeat the import.
git clone https://github.com/mjao1/cnn-fpga.git build/upstream-cnn-fpga
git -C build/upstream-cnn-fpga checkout d06a9b88ec563976aa9b6176f3589d1081f03b4f
python3 tools/mnist_assets.py import --source build/upstream-cnn-fpga
python3 tools/mnist_assets.py audit
python3 -m unittest discover -s tests -p test_mnist_assets.py -v

# Optional independent authenticity verification; download test data only.
mkdir -p build/mnist-audit
curl -fL https://storage.googleapis.com/cvdf-datasets/mnist/t10k-images-idx3-ubyte.gz \
  -o build/mnist-audit/t10k-images-idx3-ubyte.gz
curl -fL https://storage.googleapis.com/cvdf-datasets/mnist/t10k-labels-idx1-ubyte.gz \
  -o build/mnist-audit/t10k-labels-idx1-ubyte.gz
python3 tools/mnist_assets.py audit --numeric --mnist-test-dir build/mnist-audit \
  --report build/mnist-audit/report.json
```

The last command expects the two `t10k-*.gz` files from the MNIST CVDF mirror,
with checksums pinned in the tool and matched to
[TensorFlow Datasets' checksum list](https://github.com/tensorflow/datasets/blob/master/tensorflow_datasets/url_checksums/mnist.txt).
It needs NumPy only for the optional upstream numerical audit, never TensorFlow
or a training/export entry point. No target build or deployment is performed by
these commands.
