# Pinned pretrained LeNet-5 assets

Source: [mjao1/cnn-fpga](https://github.com/mjao1/cnn-fpga), commit
`d06a9b88ec563976aa9b6176f3589d1081f03b4f`. All files under `upstream/` are copied
unchanged from that revision. [manifest.json](manifest.json) records the original
file SHA-256, parsed byte SHA-256, shapes, storage layouts, parameter ranges,
labels and relevant source-code evidence. The source repository did not include
a license file at this revision; original attribution is retained.

The import includes 44,190 signed INT8 weight bytes and 236 signed INT8 bias
bytes. The exported FC coefficients **already include the source's division by
2**; do not apply that factor again. Q1.7 uses scale 1/128 and zero point 0.
Inference uses arithmetic right shift by 7, then saturation, with no rounding
increment. No weights were trained, regenerated, randomized or re-quantized.
The original H5, RTL, bitstream and training/export scripts are not imported.
Their relevant hashes/URLs are in the manifest. The NumPy source file is retained
only to reproduce the audit, not included in firmware or run as a training tool.

The included files comprise:

- Ten `weights_mem/*.mem` files plus `quantization_info.txt`.
- Eight `sim/cnn/golden_vectors/*_expected.mem` files, associated with digit 4.
- Ten labeled raw pixel `.txt` / Q1.7 `.mem` pairs and the source `input_image.mem`.
- All 1,000 existing `sim/cnn/test_images_bulk/` inputs, 100 per ground-truth digit.
- `python/accuracy_compare.py` for the upstream-function audit; the original
  README and arithmetic RTL are referenced by URL/hash in the manifest.

The `.txt` format is **label followed by 784 raw uint8 pixels**. These ten
examples are used unchanged by the browser preset feature. Their official test indices are:

| Label | MNIST test index |
|---|---:|
| 0 | 3 |
| 1 | 2 |
| 2 | 1 |
| 3 | 18 |
| 4 | 4 |
| 5 | 8 |
| 6 | 11 |
| 7 | 0 |
| 8 | 61 |
| 9 | 7 |

The audit independently matched every raw example and all 1,000 quantized bulk
inputs to the official MNIST **test** data and labels. The gzip hashes match
[TensorFlow Datasets' checksum list](https://github.com/tensorflow/datasets/blob/master/tensorflow_datasets/url_checksums/mnist.txt).
No training data was downloaded. The official gzip files remain in ignored build/.

[audit_report.json](audit_report.json) records a run of four reviewed upstream
NumPy functions with parameters loaded from these exact `.mem` files. It skips
TensorFlow imports, H5 loading, all exporters and every training/generator entry
point. It reproduced 6,070/6,070 digit-4 golden bytes and 982/1,000 bulk predictions
correct. This is **upstream-function import verification**, not accuracy measured
by our C reference, MicroBlaze backend or FPGA. See the separate
[implementation verification](../../hardware/accelerator/docs/bringup.md) for
those results.
The source README's claims remain source claims, even though this audit agrees.

```sh
# Standard-library integrity/preprocessing checks, no network or target access:
python3 tools/mnist_assets.py audit

# Optional NumPy numeric audit, with local official test-set verification:
python3 tools/mnist_assets.py audit --numeric --mnist-test-dir build/mnist-audit \
  --report build/mnist-audit/report.json
```

The [64-MAC implementation plan](../../hardware/accelerator/docs/implementation_plan.md)
defines exact arithmetic/layout, portable C and hardware verification gates,
browser integration, the additive ABI 1.1 floor-shift opcode, and the fastest
route to a genuine hybrid hardware inference demo. The implemented PIO interface
and matched hardware/firmware build are documented in [bring-up](../../hardware/accelerator/docs/bringup.md).
Builds against the preserved non-accelerator BSP advertise MNIST unavailable.
