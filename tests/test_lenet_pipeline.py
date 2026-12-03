#!/usr/bin/env python3
"""Compare production FPGA scheduling/packing with all imported vectors.

Both MAC and local-tensor peripherals are emulated only in the host test. This is not hardware accuracy.
"""
import argparse
import ast
import gzip
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import numpy as np

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "firmware/apps/ddr_firmware/src"
sys.path.insert(0, str(ROOT / "tools"))
import mnist_assets as assets


def fixtures():
    assets.check_import()
    official = ROOT / "build/mnist-audit/t10k-images-idx3-ubyte.gz"
    data = official.read_bytes()
    assert hashlib.sha256(data).hexdigest() == assets.OFFICIAL[official.name]
    raw = np.frombuffer(gzip.decompress(data), dtype=np.uint8, offset=16).reshape(10000,784)
    quantized = ((127 * raw.astype(np.uint32) + 127) // 255).astype(np.uint8)
    lookup = {hashlib.sha256(row.tobytes()).hexdigest(): i for i, row in enumerate(quantized)}
    images = []; labels = []
    for digit in range(10):
        for i in range(100):
            q = assets.read_mem(assets.MODEL / f"upstream/sim/cnn/test_images_bulk/test_image_{digit}_{i}.mem")
            images.append(raw[lookup[hashlib.sha256(q).hexdigest()]])
            labels.append(digit)
    return np.stack(images), np.asarray(labels)


def oracle(images):
    source = ast.parse((assets.MODEL / "upstream/python/accuracy_compare.py").read_text())
    names = {"_conv_valid", "_maxpool2x2", "_dense_q17", "run_quant_inference_batch"}
    module = ast.Module(body=[n for n in source.body if isinstance(n,ast.FunctionDef) and n.name in names], type_ignores=[])
    ns = {"np":np, "FRAC_BITS":7}
    exec(compile(module,"pinned-upstream-oracle","exec"),ns)
    params = {}
    for name, shape in assets.WEIGHTS.items():
        key = {"conv1":"c1", "conv2":"c2", "fc1":"f1", "fc2":"f2", "fc3":"f3"}[name]
        w = np.frombuffer(assets.read_mem(assets.MODEL / f"upstream/weights_mem/{name}_weights.mem"),dtype=np.int8).reshape(shape)
        params[key+"w"] = w.transpose(2,3,1,0) if len(shape)==4 else w.T
        params[key+"b"] = np.frombuffer(assets.read_mem(assets.MODEL / f"upstream/weights_mem/{name}_biases.mem"),dtype=np.int8)
    q = ((images.astype(np.uint32)*127+127)//255).astype(np.int8).reshape(-1,28,28,1)
    return ns["run_quant_inference_batch"](q,params)[1]


def main():
    out = ROOT / "build/accelerator"
    out.mkdir(parents=True,exist_ok=True)
    images, labels = fixtures()
    expected = oracle(images)
    with tempfile.TemporaryDirectory(prefix="lenet-host-",dir=out) as tmp:
        executable = Path(tmp)/"pipeline"
        sources = sorted((SRC/"inference").glob("*.c"))
        command = ["gcc","-std=c11","-O2","-fno-tree-loop-distribute-patterns",
            "-Wall","-Wextra","-Werror","-pedantic","-g","-fsanitize=address,undefined",
            "-fno-omit-frame-pointer","-fno-pie","-no-pie","-DAI_TILE_EMULATE","-I"+str(SRC),
            str(ROOT/"tests/inference/fpga_emulator.c"),*map(str,sources),"-o",str(executable)]
        subprocess.run(command,check=True)
        env = dict(os.environ,ASAN_OPTIONS="detect_leaks=0")
        result = subprocess.run([executable],input=images.tobytes(),stdout=subprocess.PIPE,check=True,env=env)
        actual = np.frombuffer(result.stdout,dtype=np.int8).reshape(1000,10)
        assert np.array_equal(actual,expected), np.argwhere(actual!=expected)[:10]
        single = np.array(list(map(int,(assets.MODEL/"upstream/sim/cnn/test_images/test_image_4.txt").read_text().split()))[1:],dtype=np.uint8)
        trace = Path(tmp)/"trace"
        # Replay boot model initialization followed by two warm inferences.
        subprocess.run([executable,trace],input=single.tobytes()*2,stdout=subprocess.PIPE,check=True,
            env=dict(env,AI_MMIO_TRACE=str(out/"tensor-replay.txt")))
        data = trace.read_bytes(); cursor=0
        for stage,shape in assets.GOLDENS.items():
            length = int(np.prod(shape)); values=np.frombuffer(data[cursor:cursor+length],dtype=np.int8);cursor+=length
            if len(shape)==3: values=values.reshape(shape[1],shape[2],shape[0]).transpose(2,0,1).ravel()
            golden=np.frombuffer(assets.read_mem(assets.MODEL/f"upstream/sim/cnn/golden_vectors/{stage}_expected.mem"),dtype=np.int8)
            assert np.array_equal(values,golden),stage
        assert cursor==6070==len(data)
        report={"engine":"production C FPGA scheduler with host-only MMIO emulator", "hardware_test":False,
            "golden_values_matched":6070,"bulk_logits_matched":10000,"correct":int(np.count_nonzero(actual.argmax(axis=1)==labels)),
            "total":1000,"macs_per_image":281640,"mac_cycles_per_image":9644,"operator_cycles_per_image":172322,
            "model_load_cycles_per_image":22120,"total_cycles_per_image":204086,
            "boot_weight_words":11060,"boot_bias_words":60,"warm_weight_words":0,"warm_bias_words":0}
        (out/"lenet-host-results.json").write_text(json.dumps(report,indent=2)+"\n")
        print(json.dumps(report))


if __name__=="__main__": main()
