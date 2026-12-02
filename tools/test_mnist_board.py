#!/usr/bin/env python3
"""Compare actual FPGA HTTP results with pinned upstream logits on fixed MNIST inputs."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime, timezone
import hashlib
import json
from pathlib import Path
import sys
import threading
import time
import numpy as np
from test_http_board import exchange

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/"tests"))
from test_lenet_pipeline import fixtures, oracle


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host",default="192.168.1.50")
    parser.add_argument("--count",type=int,default=1000)
    parser.add_argument("--report",type=Path,default=ROOT/"build/accelerator/board-results.json")
    args=parser.parse_args()
    if not 1<=args.count<=1000: parser.error("count must be 1..1000")
    images,labels=fixtures();expected=oracle(images)
    # Interleave classes for short smoke runs; the complete run retains all 1,000.
    order=[d*100+i for i in range(100) for d in range(10)][:args.count]
    stop=threading.Event(); health=[]
    def health_worker():
        while not stop.is_set():
            start=time.monotonic()
            req=b"GET /api/health HTTP/1.1\r\nHost: board\r\n\r\n"
            status,_,body=exchange(args.host,80,req)
            assert status==200 and json.loads(body)["network_ready"]
            health.append((time.monotonic()-start)*1000)
            stop.wait(.05)
    records=[];confusion=[[0]*10 for _ in range(10)]
    with ThreadPoolExecutor(max_workers=1) as pool:
        worker=pool.submit(health_worker)
        try:
            for iteration,index in enumerate(order):
                payload=images[index].tobytes()
                head=b"POST /api/infer/mnist?backend=fpga HTTP/1.1\r\nHost: board\r\nContent-Type: application/octet-stream\r\nContent-Length: 784\r\n\r\n"
                status,_,body=exchange(args.host,80,head+payload,half_close=bool(iteration%2))
                result=json.loads(body)
                assert status==200, (status,result)
                assert result["backend"]=="fpga" and result["execution"]=="fpga-mac-cpu-epilogue-pio",result
                assert result["values"]==expected[index].astype(int).tolist(),(index,result,expected[index])
                assert result["accelerated_macs"]==281640 and result["accelerator_cycles"]==9644,result
                prediction=int(expected[index].argmax());assert result["predicted_class"]==prediction
                confusion[int(labels[index])][prediction]+=1
                records.append({"bulk_index":index,"label":int(labels[index]),"predicted":prediction,
                                "latency_us":result["latency_us"],"values":result["values"]})
                if iteration%25==0:print(f"FPGA {iteration+1}/{args.count}: exact logits, latency {result['latency_us']/1000:.1f} ms",flush=True)
        finally:
            stop.set(); worker.result()
    correct=sum(row[i] for i,row in enumerate(confusion))
    report={"hardware_test":True,"backend":"fpga","execution":"fpga-mac-cpu-epilogue-pio",
        "measured_at_utc":datetime.now(timezone.utc).isoformat(),
        "upstream_commit":"d06a9b88ec563976aa9b6176f3589d1081f03b4f",
        "raw_inputs_sha256":hashlib.sha256(images[order].tobytes()).hexdigest(),
        "labels_sha256":hashlib.sha256(labels[order].astype(np.uint8).tobytes()).hexdigest(),
        "reference_logits_sha256":hashlib.sha256(expected[order].astype(np.int8).tobytes()).hexdigest(),
        "samples":len(records),"correct":correct,"accuracy_percent":100*correct/len(records),"confusion_matrix":confusion,
        "all_logits_match_upstream":True,"macs_per_image":281640,"core_cycles_per_image":9644,
        "health_requests":len(health),"health_max_ms":max(health) if health else None,
        "latency_ms":{"min":min(r["latency_us"] for r in records)/1000,
            "max":max(r["latency_us"] for r in records)/1000,
            "mean":sum(r["latency_us"] for r in records)/len(records)/1000},"records":records}
    args.report.parent.mkdir(parents=True,exist_ok=True)
    args.report.write_text(json.dumps(report,indent=2)+"\n")
    print(json.dumps({k:v for k,v in report.items() if k!="records"}),flush=True)


if __name__=="__main__":main()
