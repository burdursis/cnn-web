#!/usr/bin/env python3
"""Offline Chromium smoke test; fixture fetch responses never contact the FPGA."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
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
  else if (url.startsWith('/api/infer/')) {
    if (!(options.body instanceof Uint8Array) || options.body.length !== 784 || options.headers['Content-Type'] !== 'application/octet-stream')
      throw new Error('Incorrect binary transfer');
    if (url.includes('/mnist?')) { status = 503; result = {error:'unsupported'}; }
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
    document.getElementById('file').dispatchEvent(new Event('change'));
    for (let i = 0; i < 30 && !document.getElementById('message').textContent.includes('Image converted'); i++) await wait();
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
    html = (WEB / "index.html").read_text().replace('<link rel="stylesheet" href="/style.css">',
        "<style>" + (WEB / "style.css").read_text() + "</style>")
    for name in ("preprocess.js", "app.js"):
        html = html.replace(f'<script src="/{name}"></script>', "<script>" + (WEB / name).read_text() + "</script>")
    html = html.replace("</head>", "<script>" + MOCK + "</script></head>")
    html = html.replace("</body>", "<script>" + (ROOT / "tests/web/preprocess_tests.js").read_text() + SMOKE + "</script></body>")
    fixture = out / "fixture.html"
    fixture.write_text(html)
    with tempfile.TemporaryDirectory(prefix="chrome-http-", dir=out) as profile:
        command = [args.browser, "--headless", "--no-sandbox", "--disable-gpu", "--disable-dev-shm-usage",
                   "--no-first-run", "--disable-background-networking", "--no-proxy-server",
                   "--user-data-dir=" + profile, "--virtual-time-budget=3000", "--dump-dom",
                   f"--window-size={args.width},1250", "--screenshot=" + str(out / f"ui-{args.width}.png"), fixture.as_uri()]
        result = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=45)
    (out / "browser.log").write_text(result.stderr)
    (out / "result.html").write_text(result.stdout)
    if result.returncode or 'data-tests="passed"' not in result.stdout:
        failure = re.search(r'data-failed="([^"]*)"', result.stdout)
        raise SystemExit(failure.group(1) if failure else result.stderr[-3000:])
    report = re.search(r'<pre id="test-report">(.*?)</pre>', result.stdout, re.S)
    print(report.group(1) if report else "Browser tests passed")


if __name__ == "__main__":
    main()
