#!/usr/bin/env python3
"""Import/audit pinned pretrained assets; never train or re-quantize parameters.

The numeric audit runs only four reviewed, unmodified NumPy functions from the
upstream accuracy_compare.py. It is not our future C/FPGA inference engine.
"""
import argparse
import ast
from collections import defaultdict
import gzip
import hashlib
import json
from pathlib import Path
import re
import struct
import subprocess

ROOT = Path(__file__).resolve().parents[1]
MODEL = ROOT / "models/mnist_lenet5"
COMMIT = "d06a9b88ec563976aa9b6176f3589d1081f03b4f"
REPOSITORY = "https://github.com/mjao1/cnn-fpga"
WEIGHTS = {
    "conv1": (6, 1, 5, 5), "conv2": (16, 6, 5, 5),
    "fc1": (120, 256), "fc2": (84, 120), "fc3": (10, 84),
}
GOLDENS = {
    "conv1": (6, 24, 24), "pool1": (6, 12, 12), "conv2": (16, 8, 8),
    "pool2": (16, 4, 4), "flatten": (256,), "fc1": (120,), "fc2": (84,), "fc3": (10,),
}
REFERENCE = "python/accuracy_compare.py"
EVIDENCE = [
    "README.md",
    "python/train_lenet5.py", "python/test_lenet5.py", "python/generate_test_image.py",
    "python/generate_bulk_test_images.py", "python/test_fpga.py", "python/lenet5.weights.h5",
    "rtl/cnn/conv_5x5.sv", "rtl/cnn/conv_layer_1.sv", "rtl/cnn/conv_layer_2.sv",
    "rtl/cnn/fc_layer_1.sv", "rtl/cnn/fc_layer_2.sv", "rtl/cnn/fc_layer_3.sv",
    "rtl/cnn/conv1_weight_mem.v", "rtl/cnn/conv2_weight_mem.v", "rtl/cnn/fc1_weight_mem.v",
    "rtl/cnn/flatten.v", "rtl/cnn/max_pool_2x2.v", "rtl/cnn/cnn_top.sv",
    "sim/cnn/tb_cnn_top.sv", "sim/cnn/tb_cnn_top_bulk.sv",
]
# Pinned against tensorflow/datasets/url_checksums/mnist.txt. Test set only.
OFFICIAL = {
    "t10k-images-idx3-ubyte.gz": "8d422c7b0a1c1c79245a5bcf07fe86e33eeafee792b84584aec276f5a2dbc4e6",
    "t10k-labels-idx1-ubyte.gz": "f7ae60f92e00ec6debd23a6088c31dbd2371eca3ffa0defaefb259924204aec6",
}


def digest(data):
    return hashlib.sha256(data).hexdigest()


def require(condition, message):
    if not condition:
        raise ValueError(message)


def read_mem(path):
    tokens = path.read_text().split()
    require(all(re.fullmatch(r"[0-9a-fA-F]{2}", t) for t in tokens), f"Invalid hex in {path}")
    return bytes(int(t, 16) for t in tokens)


def parameter_metadata(relative, payload):
    name = Path(relative).stem
    stem, kind = name.rsplit("_", 1)
    shape = WEIGHTS[stem] if kind == "weights" else (WEIGHTS[stem][0],)
    count = 1
    for dimension in shape:
        count *= dimension
    require(len(payload) == count, f"Incorrect parameter count: {relative}")
    signed = [v if v < 128 else v - 256 for v in payload]
    return {"shape": shape, "layout": "OIHW" if len(shape) == 4 else "OI" if len(shape) == 2 else "O",
            "dtype": "int8", "scale": "1/128", "zero_point": 0,
            "min": min(signed), "max": max(signed)}


def import_assets(source):
    source = source.resolve()
    revision = subprocess.check_output(["git", "-C", str(source), "rev-parse", "HEAD"], text=True).strip()
    require(revision == COMMIT, f"Expected pinned commit {COMMIT}, got {revision}")
    paths = ["weights_mem/quantization_info.txt", REFERENCE]
    paths += [f"weights_mem/{name}_{kind}.mem" for name in WEIGHTS for kind in ("weights", "biases")]
    paths += [f"sim/cnn/golden_vectors/{stage}_expected.mem" for stage in GOLDENS]
    paths += ["sim/cnn/test_images/input_image.mem"]
    paths += [f"sim/cnn/test_images/test_image_{d}.{suffix}" for d in range(10) for suffix in ("mem", "txt")]
    paths += [f"sim/cnn/test_images_bulk/test_image_{d}_{i}.mem" for d in range(10) for i in range(100)]
    manifest = {"schema": 1, "repository": REPOSITORY, "commit": COMMIT,
        "parameters": "pretrained quantized memory bytes, unmodified",
        "quantization": {"fractional_bits": 7, "scale": "1/128", "zero_point": 0,
            "export_fc_divisor_already_baked_in": 2.0, "runtime_fc_divisor": 1,
            "requantization": "arithmetic right shift by 7; no rounding increment; saturate to int8",
            "input_u8_to_q17": "floor((127 * pixel + 127) / 255)"},
        "upstream_license_file": None, "files": [], "evidence_sources_not_imported": []}
    for relative in sorted(set(paths + EVIDENCE)):
        # Verify the checkout file against its actual pinned Git object before
        # copying. Local edits must not silently enter an attributed import.
        data = (source / relative).read_bytes()
        original = subprocess.check_output(["git", "-C", str(source), "show", f"{COMMIT}:{relative}"])
        require(data == original, f"Locally changed upstream source: {relative}")
        record = {"path": relative, "sha256": digest(data), "bytes": len(data)}
        if relative not in paths:
            record["url"] = f"{REPOSITORY}/blob/{COMMIT}/{relative}"
            manifest["evidence_sources_not_imported"].append(record)
            continue
        destination = MODEL / "upstream" / relative
        if destination.exists():
            require(destination.read_bytes() == data, f"Refusing to overwrite different imported data: {destination}")
        else:
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_bytes(data)
        if destination.suffix == ".mem":
            payload = read_mem(destination)
            record.update(elements=len(payload), payload_sha256=digest(payload))
            if relative.startswith("weights_mem/"):
                record.update(parameter_metadata(relative, payload))
            if "test_images_bulk/" in relative:
                match = re.fullmatch(r"test_image_(\d)_(\d+)\.mem", destination.name)
                record["label"] = int(match[1])
                record["source_sample_index"] = int(match[2])
                require(len(payload) == 784 and max(payload) <= 127, f"Invalid Q1.7 image {relative}")
        manifest["files"].append(record)
    (MODEL / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(f"Imported {len(manifest['files'])} exact source files at {COMMIT}")


def check_import():
    manifest = json.loads((MODEL / "manifest.json").read_text())
    require(manifest["commit"] == COMMIT, "Unexpected model revision")
    require(len(manifest["files"]) == 1041, "Unexpected asset inventory")
    expected = {item["path"] for item in manifest["files"]}
    actual = {p.relative_to(MODEL / "upstream").as_posix() for p in (MODEL / "upstream").rglob("*") if p.is_file()}
    require(actual == expected, "Unlisted or missing upstream assets")
    for record in manifest["files"]:
        path = MODEL / "upstream" / record["path"]
        data = path.read_bytes()
        require(len(data) == record["bytes"] and digest(data) == record["sha256"], f"Changed asset: {path}")
        if "elements" in record:
            values = read_mem(path)
            require(len(values) == record["elements"] and digest(values) == record["payload_sha256"], f"Changed payload: {path}")
            if record["path"].startswith("weights_mem/"):
                require(parameter_metadata(record["path"], values) == {
                    k: tuple(record[k]) if k == "shape" else record[k]
                    for k in ("shape", "layout", "dtype", "scale", "zero_point", "min", "max")}, "Parameter metadata mismatch")
    return manifest


def check_examples():
    result = []
    for digit in range(10):
        name = f"sim/cnn/test_images/test_image_{digit}"
        values = [int(v) for v in (MODEL / "upstream" / (name + ".txt")).read_text().split()]
        require(len(values) == 785 and values[0] == digit and all(0 <= v <= 255 for v in values[1:]), "Invalid raw labeled example")
        raw = bytes(values[1:])
        quantized = bytes((127 * v + 127) // 255 for v in raw)
        require(quantized == read_mem(MODEL / "upstream" / (name + ".mem")), f"Preprocessing mismatch for digit {digit}")
        result.append({"label": digit, "raw_path": name + ".txt", "raw_pixel_sha256": digest(raw),
                       "q17_pixel_sha256": digest(quantized)})
    return result


def check_input_mapping():
    def f32(value):
        return struct.unpack("<f", struct.pack("<f", value))[0]
    for pixel in range(256):
        upstream = round(f32(f32(pixel / 255.0) * 127.0))
        require(upstream == (127 * pixel + 127) // 255, f"Input mapping differs for {pixel}")
    return 256


def check_official(directory, examples):
    payloads = {}
    for name, sha in OFFICIAL.items():
        data = (directory / name).read_bytes()
        require(digest(data) == sha, f"Official MNIST checksum mismatch: {name}")
        payloads[name] = gzip.decompress(data)
    images = payloads["t10k-images-idx3-ubyte.gz"]
    labels = payloads["t10k-labels-idx1-ubyte.gz"]
    require(struct.unpack(">4I", images[:16]) == (2051, 10000, 28, 28) and len(images) == 16 + 7840000, "Invalid image IDX")
    require(struct.unpack(">2I", labels[:8]) == (2049, 10000) and len(labels) == 10008, "Invalid label IDX")
    raw_lookup, quant_lookup = defaultdict(list), defaultdict(list)
    for i in range(10000):
        pixels = images[16 + i * 784:16 + (i + 1) * 784]
        item = (i, labels[8 + i])
        raw_lookup[digest(pixels)].append(item)
        quant_lookup[digest(bytes((v * 127 + 127) // 255 for v in pixels))].append(item)
    for example in examples:
        matches = raw_lookup[example["raw_pixel_sha256"]]
        require(matches and all(label == example["label"] for _, label in matches), "Example is not an authentic matching-label test image")
        example["mnist_test_indices"] = [i for i, _ in matches]
    ambiguous = 0
    for digit in range(10):
        for i in range(100):
            path = MODEL / f"upstream/sim/cnn/test_images_bulk/test_image_{digit}_{i}.mem"
            matches = quant_lookup[digest(read_mem(path))]
            require(matches and all(label == digit for _, label in matches), f"Bulk input/label is not in official MNIST: {path.name}")
            ambiguous += len(matches) > 1
    return {"test_set_sha256": OFFICIAL, "examples_verified": 10, "bulk_verified": 1000,
            "bulk_with_multiple_same_label_matches": ambiguous}


def numerical_audit():
    import numpy as np
    # Do not import the upstream module: its imports require TensorFlow, and its
    # main regenerates parameters from H5. Evaluate only these four functions on
    # the *already imported* memory bytes. No exporters or training are called.
    source = ast.parse((MODEL / "upstream" / REFERENCE).read_text())
    functions = {"_conv_valid", "_maxpool2x2", "_dense_q17", "run_quant_inference_batch"}
    body = [node for node in source.body if isinstance(node, ast.FunctionDef) and node.name in functions]
    require({n.name for n in body} == functions, "Missing upstream numeric functions")
    namespace = {"np": np, "FRAC_BITS": 7}
    exec(compile(ast.Module(body=body, type_ignores=[]), REFERENCE, "exec"), namespace)

    def array(relative):
        values = np.frombuffer(read_mem(MODEL / "upstream" / relative), dtype=np.int8)
        return values

    params = {}
    for name, shape in WEIGHTS.items():
        key = {"conv1": "c1", "conv2": "c2", "fc1": "f1", "fc2": "f2", "fc3": "f3"}[name]
        values = array(f"weights_mem/{name}_weights.mem").reshape(shape)
        params[key + "w"] = values.transpose(2, 3, 1, 0) if name.startswith("conv") else values.T
        params[key + "b"] = array(f"weights_mem/{name}_biases.mem")
    x = array("sim/cnn/test_images/test_image_4.mem").reshape(1, 28, 28, 1)
    stages = {}
    for i in (1, 2):
        x = np.maximum(namespace["_conv_valid"](x, params[f"c{i}w"], params[f"c{i}b"]), 0)
        stages[f"conv{i}"] = x
        x = namespace["_maxpool2x2"](x)
        stages[f"pool{i}"] = x
    x = x.reshape(1, -1)
    stages["flatten"] = x
    for i in (1, 2, 3):
        x = namespace["_dense_q17"](x, params[f"f{i}w"], params[f"f{i}b"], relu=i != 3)
        stages[f"fc{i}"] = x
    golden = {}
    for name, output in stages.items():
        expected = array(f"sim/cnn/golden_vectors/{name}_expected.mem")
        actual = output.transpose(0, 3, 1, 2).ravel() if output.ndim == 4 else output.ravel()
        require(actual.shape == expected.shape, f"Golden shape mismatch {name}")
        mismatches = int(np.count_nonzero(actual != expected))
        golden[name] = {"elements": int(actual.size), "mismatches": mismatches}
        require(mismatches == 0, f"Upstream golden mismatch: {name}")
    images = np.stack([array(f"sim/cnn/test_images_bulk/test_image_{digit}_{i}.mem").reshape(28, 28, 1)
                       for digit in range(10) for i in range(100)])
    labels = np.repeat(np.arange(10), 100)
    predictions, scores = namespace["run_quant_inference_batch"](images, params)
    correct = int(np.count_nonzero(predictions == labels))
    # This records a result, not a required magic 982/1000 threshold. A changed
    # result must be investigated, never fixed by selecting/changing samples.
    return {"engine": "upstream NumPy numeric functions, imported MEM parameters",
            "our_c_reference_validated": False, "our_fpga_validated": False,
            "numpy_version": np.__version__, "digit_4_golden": golden,
            "digit_4_logits": x.ravel().astype(int).tolist(), "digit_4_class": int(np.argmax(x)),
            "bulk": {"correct": correct, "total": 1000, "accuracy_percent": correct / 10,
                "correct_per_digit": [int(np.count_nonzero(predictions[d * 100:(d + 1) * 100] == d)) for d in range(10)],
                "predictions_sha256": digest(predictions.astype(np.uint8).tobytes()),
                "signed_logits_sha256": digest(scores.astype(np.int8).tobytes())}}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    importer = sub.add_parser("import")
    importer.add_argument("--source", type=Path, required=True)
    audit = sub.add_parser("audit")
    audit.add_argument("--numeric", action="store_true", help="Run upstream NumPy audit; no TensorFlow required")
    audit.add_argument("--mnist-test-dir", type=Path, help="Directory with the two pinned official test-set gzip files")
    audit.add_argument("--report", type=Path)
    args = parser.parse_args()
    if args.action == "import":
        import_assets(args.source)
        return
    manifest = check_import()
    examples = check_examples()
    report = {"schema": 1, "upstream_commit": COMMIT, "imported_files": len(manifest["files"]),
              "parameters_bytes": sum(r["elements"] for r in manifest["files"] if r["path"].startswith("weights_mem/") and "elements" in r),
              "file_and_payload_hashes": "passed", "input_mapping_cases_verified": check_input_mapping(),
              "labeled_examples": examples}
    if args.mnist_test_dir:
        report["official_mnist_authenticity"] = check_official(args.mnist_test_dir, examples)
    if args.numeric:
        report["upstream_numeric_audit"] = numerical_audit()
    if args.report:
        args.report.parent.mkdir(parents=True, exist_ok=True)
        args.report.write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps({k: v for k, v in report.items() if k != "labeled_examples"}, indent=2))


if __name__ == "__main__":
    main()
