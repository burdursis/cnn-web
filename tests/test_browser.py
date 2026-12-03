#!/usr/bin/env python3
"""Offline Chromium smoke test; fixture fetch responses never contact the FPGA."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
WEB = ROOT / "firmware/apps/ddr_firmware/src/web"

MOCK = r"""
window.addEventListener('error', e => { document.documentElement.dataset.failed = e.message; });
const fixtures = [
  {id:'mnist',name:'MNIST (weights unavailable)',available:false,diagnostic_only:false,preprocessing:'mnist-u8-v1',input:{byte_size:784}},
  {id:'tensor-diagnostic',name:'Tensor integrity test (not inference)',available:true,diagnostic_only:true,preprocessing:'mnist-u8-v1',input:{byte_size:784}}
];
window.fetch = async (url, options) => {
  let result, status = 200;
  if (url === '/api/health') result = {network_ready:true};
  else if (url === '/api/models') result = {models:fixtures};
  else if (url === '/examples.json') result = {examples:[]};
  else if (url.startsWith('/api/infer/')) {
    if (!(options.body instanceof Uint8Array) || options.body.length !== 784 || options.headers['Content-Type'] !== 'application/octet-stream')
      throw new Error('Incorrect binary transfer');
    if (url.includes('/mnist?')) {
      if (!fixtures[0].available) { status = 503; result = {error:'unsupported'}; }
      else {
        const hit = Boolean(window.__modelLoaded);
        window.__modelLoaded = true;
        const values = [-4,1,2,-3,10,3,-2,0,1,-1];
        result = {status:'ok',backend:'fpga',latency_us:4000,predicted_class:4,
          values,scores:values.map(v=>v/128),accelerated_macs:281640,
          accelerator_cycles:204086,accelerator_clock_hz:100000000,
          model_cache_hit:hit,model_upload_words:hit?0:11060,bias_upload_words:hit?0:60};
      }
    }
    else {
      let crc = 0xffffffff, sum = 0;
      for (const v of options.body) { sum += v; crc ^= v; for (let bit = 0; bit < 8; bit++) crc = (crc >>> 1) ^ (0xedb88320 & -(crc & 1)); }
      result = {model:'tensor-diagnostic',status:'diagnostic_only',backend:'cpu',latency_us:1000,values:[(crc ^ 0xffffffff) >>> 0,sum]};
    }
  } else throw new Error('Unexpected fetch: ' + url);
  return {ok:status === 200,status,json:async () => result};
};
"""
SMOKE = r"""
(async () => {
  try {
    const checks = [testPreprocess()];
    const wait = () => new Promise(r => setTimeout(r, 50));
    await wait();
    const check = (v, s) => { if (!v) throw new Error(s); };
    check(document.querySelectorAll('#scores .score').length === 10, 'ten score rows');
    check(document.getElementById('network').textContent.includes('online'), 'health status');
    check(document.getElementById('model').options.length === 2, 'model registry');
    document.getElementById('predict').click();
    for (let i = 0; i < 100 && document.getElementById('predict').disabled; i++) await wait();
    check(document.getElementById('message').textContent.includes('503: unsupported'), 'MNIST error is explicit');
    document.getElementById('model').value = 'tensor-diagnostic';
    document.getElementById('model').dispatchEvent(new Event('change'));
    document.getElementById('predict').click();
    for (let i = 0; i < 100 && document.getElementById('predict').disabled; i++) await wait();
    check(document.getElementById('message').textContent.includes('diagnostic output'), 'diagnostic label');
    check(document.getElementById('digit').textContent === '—', 'diagnostic is never a prediction');
    check(!document.getElementById('diagnostic').hidden, 'checksum visible');
    check(document.getElementById('latency').textContent.endsWith(' ms'), 'inference time in milliseconds');
    check(document.getElementById('request-time').textContent.endsWith(' ms'), 'HTTP-inclusive request time');
    check(document.getElementById('fpga-time').textContent==='—', 'CPU diagnostic has no FPGA timing');
    check(!document.getElementById('predict').disabled, 'button recovers');
    const p = document.getElementById('preview').getContext('2d').getImageData(0,0,28,28).data;
    check(p.every((v, i) => i % 4 === 3 ? v === 255 : v === 0), 'exact blank tensor preview');
    // Exercise the actual file upload path, image decode and grayscale preview.
    const source = document.createElement('canvas'); source.width = source.height = 40;
    const ctx = source.getContext('2d'); ctx.fillStyle = '#fff'; ctx.fillRect(0,0,40,40);
    ctx.fillStyle = '#000'; ctx.fillRect(12,6,6,27);
    const blob = await new Promise(r => source.toBlob(r));
    const dt = new DataTransfer(); dt.items.add(new File([blob], 'digit.png', {type:'image/png'}));
    document.getElementById('file').files = dt.files;
    await document.getElementById('file').onchange();
    check(document.getElementById('message').textContent.includes('Image converted'), 'file upload conversion: ' + document.getElementById('message').textContent);
    const pixels = document.getElementById('preview').getContext('2d').getImageData(0,0,28,28).data;
    check(pixels.some((v, i) => i % 4 === 0 && v > 0), 'uploaded ink visible');
    check(pixels[0] === 0 && pixels[3] === 255, 'uploaded background black');
    let expectedCrc = 0xffffffff, expectedSum = 0;
    for (let i = 0; i < pixels.length; i += 4) {
      const v = pixels[i]; expectedSum += v; expectedCrc ^= v;
      for (let bit = 0; bit < 8; bit++) expectedCrc = (expectedCrc >>> 1) ^ (0xedb88320 & -(expectedCrc & 1));
    }
    document.getElementById('predict').click();
    for (let i = 0; i < 100 && document.getElementById('predict').disabled; i++) await wait();
    check(document.getElementById('diagnostic').textContent.includes(((expectedCrc ^ 0xffffffff) >>> 0).toString(16).padStart(8, '0')), 'uploaded pixels match board CRC');
    check(document.getElementById('diagnostic').textContent.includes('Pixel sum: ' + expectedSum), 'uploaded pixel sum');
    // The same UI must distinguish first model upload from subsequent reuse.
    fixtures[0].available = true;
    document.getElementById('model').value = 'mnist';
    document.getElementById('model').dispatchEvent(new Event('change'));
    for (const state of ['loaded', 'reused']) {
      document.getElementById('predict').click();
      for (let i = 0; i < 100 && document.getElementById('predict').disabled; i++) await wait();
      check(document.getElementById('digit').textContent === '4', 'hardware class display');
      check(document.getElementById('message').textContent.includes('Model ' + state), 'model cache state ' + state);
      check(document.getElementById('fpga-time').textContent === '2040.86 µs', 'model loader cycles included');
    }
    checks.push('browser: registry, health, MNIST error, binary POST, diagnostic labeling, preview, image upload and exact CRC passed');
    if (document.documentElement.dataset.failed) throw new Error(document.documentElement.dataset.failed);
    document.documentElement.dataset.tests = 'passed';
    const report = document.createElement('pre'); report.id = 'test-report'; report.textContent = checks.join('\n'); document.body.append(report);
  } catch (e) { document.documentElement.dataset.tests = 'failed'; document.documentElement.dataset.failed = e.stack || e.message; }
})();
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--browser", default=shutil.which("google-chrome") or shutil.which("chromium"))
    parser.add_argument("--width", type=int, default=1120)
    args = parser.parse_args()
    if not args.browser:
        raise SystemExit("Install Chromium/Chrome or supply --browser")
    out = ROOT / "build/http-web-tests"
    out.mkdir(parents=True, exist_ok=True)
    html, count = re.subn(r'<link\b(?=[^>]*\bhref="/style\.css")[^>]*>',
        lambda _: "<style>" + (WEB / "style.css").read_text() + "</style>", (WEB / "index.html").read_text())
    assert count == 1, "Expected one local stylesheet"
    for name in ("preprocess.js", "app.js"):
        html, count = re.subn(r'<script\b(?=[^>]*\bsrc="/' + re.escape(name) + r'")[^>]*>\s*</script>',
            lambda _: "<script>" + (WEB / name).read_text() + "</script>", html)
        assert count == 1, f"Expected one local script: {name}"
    html = html.replace("</head>", "<script>" + MOCK + "</script></head>")
    html = html.replace("</body>", "<script>" + (ROOT / "tests/web/preprocess_tests.js").read_text() + "</script></body>")
    fixture = out / "fixture.html"
    fixture.write_text(html)
    # Use real browser time: virtual-time budgets race asynchronous Blob/PNG
    # decoding and can dump the document before image.decode() finishes.
    command = [sys.executable, ROOT / "tests/test_live_browser.py", "--fixture", "--url", fixture.as_uri(),
               "--browser", args.browser, "--output", out, "--width", str(args.width)]
    result = subprocess.run(list(map(str, command)), stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=60)
    (out / "browser.log").write_text(result.stderr)
    if result.returncode:
        raise SystemExit(result.stderr[-4000:])
    print(result.stdout.strip())


if __name__ == "__main__":
    main()
