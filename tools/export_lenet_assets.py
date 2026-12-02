#!/usr/bin/env python3
"""Lossless MEM->C parameter embedding and authentic raw-pixel browser presets."""
import argparse
import base64
import hashlib
import json
from pathlib import Path
import mnist_assets as assets

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "firmware/apps/ddr_firmware/src"


def outputs():
    assets.check_import()
    parts = ['/* Generated losslessly by tools/export_lenet_assets.py. No requantization. */', '#include "lenet_weights.h"']
    payload = bytearray()
    for name in assets.WEIGHTS:
        for kind in ("weights", "biases"):
            data = assets.read_mem(assets.MODEL / f"upstream/weights_mem/{name}_{kind}.mem")
            payload.extend(data)
            parts.append(f"static const int8_t {name}_{kind}[{len(data)}] = {{")
            for start in range(0, len(data), 24):
                parts.append("    " + ",".join(str(x if x < 128 else x - 256) for x in data[start:start + 24]) + ",")
            parts.append("};")
    parts.append('const char lenet_parameters_sha256[] = "' + hashlib.sha256(payload).hexdigest() + '";')
    parts.append("const lenet_layer_t lenet_layers[5] = {")
    shapes = [(28,28,1,6,5,24,24), (12,12,6,16,5,8,8), (1,1,256,120,0,1,1),
              (1,1,120,84,0,1,1), (1,1,84,10,0,1,1)]
    for name, shape in zip(assets.WEIGHTS, shapes):
        parts.append(f"    {{ {name}_weights, {name}_biases, " + ",".join(map(str, shape)) + " },")
    parts += ["};", ""]
    examples = []
    for digit in range(10):
        values = list(map(int, (assets.MODEL / f"upstream/sim/cnn/test_images/test_image_{digit}.txt").read_text().split()))
        assert len(values) == 785 and values[0] == digit
        examples.append({"label": digit, "pixels": base64.b64encode(bytes(values[1:])).decode()})
    return {SRC / "inference/lenet_weights.c": "\n".join(parts),
            SRC / "web/examples.json": json.dumps({"source": assets.COMMIT, "examples": examples}, separators=(",", ":")) + "\n"}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    for path, text in outputs().items():
        if args.check:
            if not path.exists() or path.read_text() != text:
                raise SystemExit(f"Stale generated asset: {path}")
        else:
            path.write_text(text)
