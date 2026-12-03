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
    parser.add_argument("--require-preloaded",action="store_true",help="Require zero model uploads starting with the first inference")
    parser.add_argument("--report",type=Path,default=ROOT/"build/accelerator/board-results.json")
    args=parser.parse_args()
    if not 1<=args.count<=1000: parser.error("count must be 1..1000")
    images,labels=fixtures();expected=oracle(images)
    # Interleave classes for short smoke runs; the complete run retains all 1,000.
    order=[d*100+i for i in range(100) for d in range(10)][:args.count]
    stop=threading.Event(); health=[]; health_errors=[]; transport_errors=[]; busy_events=[]
    def health_worker():
        while not stop.is_set():
            start=time.monotonic()
            req=b"GET /api/health HTTP/1.1\r\nHost: board\r\n\r\n"
            try:
                status,_,body=exchange(args.host,80,req)
                assert status==200 and json.loads(body)["network_ready"]
                health.append((time.monotonic()-start)*1000)
            except OSError as error:
                health_errors.append({"error":str(error),"elapsed_ms":(time.monotonic()-start)*1000})
            stop.wait(.05)
    records=[];confusion=[[0]*10 for _ in range(10)]
    args.report.parent.mkdir(parents=True,exist_ok=True)
    def checkpoint():
        args.report.with_suffix(".partial.json").write_text(json.dumps({"complete":False,
            "records":records,"inference_transport_errors":transport_errors,"health_transport_errors":health_errors,
            "busy_events":busy_events},indent=2)+"\n")
    run_started=time.monotonic()
    with ThreadPoolExecutor(max_workers=1) as pool:
        worker=pool.submit(health_worker)
        try:
            for iteration,index in enumerate(order):
                payload=images[index].tobytes()
                head=b"POST /api/infer/mnist?backend=fpga HTTP/1.1\r\nHost: board\r\nContent-Type: application/octet-stream\r\nContent-Length: 784\r\n\r\n"
                request_started=time.monotonic()
                # Inference is read-only/idempotent. Retry only socket failures,
                # never incorrect logits, firmware errors or job timeouts.
                for attempt in range(5):
                    try:
                        status,_,body=exchange(args.host,80,head+payload,half_close=bool(iteration%2))
                        request_elapsed=(time.monotonic()-request_started)*1000
                        if status==503 and json.loads(body).get("error")=="busy":
                            busy_events.append({"bulk_index":index,"attempt":attempt+1})
                            if attempt==4: raise AssertionError("FPGA remained busy across five attempts")
                            time.sleep(.25*(attempt+1));continue
                        break
                    except OSError as error:
                        transport_errors.append({"bulk_index":index,"attempt":attempt+1,"error":str(error)})
                        if attempt==4: raise
                        time.sleep(.25*(attempt+1))
                result=json.loads(body)
                assert status==200, (status,result)
                assert result["backend"]=="fpga" and result["execution"]=="fpga-local-tensors",result
                assert result["values"]==expected[index].astype(int).tolist(),(index,result,expected[index])
                assert result["accelerated_macs"]==281640 and result["accelerator_cycles"]==204086,result
                assert result["mac_cycles"]==9644 and result["operator_cycles"]==172322,result
                assert result["model_load_cycles"]==22120,result
                if args.require_preloaded:
                    assert result["model_cache_hit"] and result["model_upload_words"]==0 and result["bias_upload_words"]==0,result
                if result["model_cache_hit"]:
                    assert result["model_upload_words"]==0 and result["bias_upload_words"]==0,result
                else:
                    assert iteration==0 and result["model_upload_words"]==11060 and result["bias_upload_words"]==60,result
                assert result["accelerator_clock_hz"]==100000000,result
                prediction=int(expected[index].argmax());assert result["predicted_class"]==prediction
                confusion[int(labels[index])][prediction]+=1
                records.append({"bulk_index":index,"label":int(labels[index]),"predicted":prediction,
                                "latency_us":result["latency_us"],"http_wall_ms":request_elapsed,
                                "model_cache_hit":result["model_cache_hit"],
                                "model_upload_words":result["model_upload_words"],
                                "bias_upload_words":result["bias_upload_words"],"values":result["values"]})
                if iteration%25==0:
                    checkpoint()
                    print(f"FPGA {iteration+1}/{args.count}: exact logits, latency {result['latency_us']/1000:.1f} ms; transport retries {len(transport_errors)}",flush=True)
        finally:
            stop.set(); checkpoint(); worker.result()
    correct=sum(row[i] for i,row in enumerate(confusion))
    elapsed=time.monotonic()-run_started
    job_ms=[r["latency_us"]/1000 for r in records]
    http_ms=[r["http_wall_ms"] for r in records]
    def distribution(values):
        return {"min":min(values),"max":max(values),"mean":sum(values)/len(values),
                "median":float(np.median(values)),"p95":float(np.percentile(values,95))}
    report={"hardware_test":True,"backend":"fpga","execution":"fpga-local-tensors",
        "measured_at_utc":datetime.now(timezone.utc).isoformat(),
        "upstream_commit":"d06a9b88ec563976aa9b6176f3589d1081f03b4f",
        "raw_inputs_sha256":hashlib.sha256(images[order].tobytes()).hexdigest(),
        "labels_sha256":hashlib.sha256(labels[order].astype(np.uint8).tobytes()).hexdigest(),
        "reference_logits_sha256":hashlib.sha256(expected[order].astype(np.int8).tobytes()).hexdigest(),
        "samples":len(records),"correct":correct,"accuracy_percent":100*correct/len(records),"confusion_matrix":confusion,
        "all_logits_match_upstream":True,"macs_per_image":281640,"core_cycles_per_image":204086,
        "mac_cycles_per_image":9644,"operator_cycles_per_image":172322,
        "model_load_cycles_per_image":22120,"core_clock_hz":100000000,"core_active_us":2040.86,
        "warm_samples":sum(r["model_cache_hit"] for r in records),
        "preloaded_required":args.require_preloaded,"first_request_cache_hit":records[0]["model_cache_hit"],
        "mac_array_utilization_percent":100*281640/(64*9644),
        "latency_resolution_us":1000,"elapsed_seconds":elapsed,"measured_throughput_fps":len(records)/elapsed,
        "health_requests":len(health),"health_max_ms":max(health) if health else None,
        "inference_transport_errors":transport_errors,"health_transport_errors":health_errors,
        "busy_events":busy_events,
        "continuous_health_success":not health_errors,
        "latency_ms":distribution(job_ms),"http_wall_ms":distribution(http_ms),"records":records}
    warm_ms=[r["latency_us"]/1000 for r in records if r["model_cache_hit"]]
    if warm_ms: report["warm_latency_ms"]=distribution(warm_ms)
    args.report.parent.mkdir(parents=True,exist_ok=True)
    args.report.write_text(json.dumps(report,indent=2)+"\n")
    args.report.with_suffix(".partial.json").unlink(missing_ok=True)
    print(json.dumps({k:v for k,v in report.items() if k!="records"}),flush=True)


if __name__=="__main__":main()
