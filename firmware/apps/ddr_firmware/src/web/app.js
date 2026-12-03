'use strict';
// The browser prepares raw pixels and displays API results.
// No neural network computation runs in the browser.
const $ = id => document.getElementById(id);
const draw = $('draw'), dc = draw.getContext('2d', {willReadFrequently: true});
const pc = $('preview').getContext('2d');
let bytes = new Uint8Array(784), models = [], drawing = false, last, busy = false;
let expectedLabel = null;
const supportsInput = m => m &&
    ['mnist-u8-v1', 'mnist-lenet5-u8-q17-v1'].includes(m.preprocessing) &&
    m.input.byte_size === 784;
function message(text, error = false) {
  $('message').textContent = text;
  $('message').classList.toggle('error', error);
}
function resetResult() {
  // Clear previous predictions and timings when the input changes.
  $('digit').textContent = '—';
  $('result-backend').textContent = 'Waiting for input';
  $('diagnostic').hidden = true;
  for (const id of ['latency', 'fpga-time', 'request-time', 'request-fps']) $(id).textContent = '—';
  for (const el of document.querySelectorAll('.bar')) el.style.width = '0%';
  for (const el of document.querySelectorAll('.score output')) el.textContent = '—';
}
function preview() {
  const im = pc.createImageData(28, 28);
  for (let i = 0; i < bytes.length; i++) {
    im.data.set([bytes[i], bytes[i], bytes[i], 255], i * 4);
  }
  pc.putImageData(im, 0, 0);
  resetResult();
}
function update() {
  expectedLabel = null;
  bytes = MnistPreprocess.tensor(dc.getImageData(0, 0, 280, 280).data, 280, 280, false);
  preview();
}
function clear() {
  dc.fillStyle = '#000';
  dc.fillRect(0, 0, 280, 280);
  update();
}
function pos(e) {
  const r = draw.getBoundingClientRect();
  return [(e.clientX - r.left) * 280 / r.width, (e.clientY - r.top) * 280 / r.height];
}
draw.addEventListener('pointerdown', e => {
  if (busy) return;
  drawing = true;
  last = pos(e);
  draw.setPointerCapture(e.pointerId);
  dc.fillStyle = '#fff';
  dc.beginPath();
  dc.arc(last[0], last[1], 10, 0, Math.PI * 2);
  dc.fill();
  update();
});
draw.addEventListener('pointermove', e => {
  if (!drawing || busy) return;
  const next = pos(e);
  dc.strokeStyle = '#fff';
  dc.lineWidth = 20;
  dc.lineCap = 'round';
  dc.beginPath();
  dc.moveTo(...last);
  dc.lineTo(...next);
  dc.stroke();
  last = next;
  update();
});
for (const event of ['pointerup', 'pointercancel', 'lostpointercapture'])
  draw.addEventListener(event, () => {
    drawing = false;
  });
$('clear').onclick = clear;
$('file').onchange = async () => {
  const file = $('file').files[0];
  if (!file) return;
  if (file.size > 8000000) {
    message('Choose an image smaller than 8 MB.', true);
    return;
  }
  const url = URL.createObjectURL(file);
  try {
    const image = new Image();
    image.src = url;
    await image.decode();
    if (image.width * image.height > 16000000) throw new Error('Image exceeds 16 megapixels.');
    const c = document.createElement('canvas');
    c.width = image.width;
    c.height = image.height;
    const ctx = c.getContext('2d');
    ctx.drawImage(image, 0, 0);
    expectedLabel = null;
    const exact =
        models.find(m => m.id === $('model').value)?.preprocessing === 'mnist-lenet5-u8-q17-v1';
    bytes = MnistPreprocess.tensor(
        ctx.getImageData(0, 0, c.width, c.height).data, c.width, c.height, true, exact);
    preview();
    dc.imageSmoothingEnabled = false;
    dc.drawImage($('preview'), 0, 0, 280, 280);
    message('Image converted. The preview shows the exact 784 bytes ready to send.');
  } catch (e) {
    message('Could not read image: ' + e.message, true);
  } finally {
    URL.revokeObjectURL(url);
    $('file').value = '';
  }
};
for (let i = 0; i < 10; i++) {
  const row = document.createElement('div');
  row.className = 'score';
  row.innerHTML =
      `<span>${i}</span><div class="track"><div class="bar"></div></div><output>—</output>`;
  $('scores').append(row);
}
async function request(path, options = {}) {
  // Requests use the HTTP server on the board; no external service is needed.
  const controller = new AbortController(), timer = setTimeout(() => controller.abort(), 12000);
  try {
    const response = await fetch(path, {...options, signal: controller.signal, cache: 'no-store'});
    const data = await response.json();
    if (!response.ok) throw new Error(`${response.status}: ${data.error || 'Request failed'}`);
    return data;
  } finally {
    clearTimeout(timer);
  }
}
function selectModel() {
  const m = models.find(m => m.id === $('model').value);
  if (!m) return;
  $('model-info').textContent = m.diagnostic_only ?
      'Integrity test only. Returns CRC32 and pixel sum; no digit recognition.' :
      m.available ?
      'Model parameters are loaded once and reused on FPGA. All inference operators and intermediate tensors stay on FPGA.' :
      'MNIST accelerator unavailable in this firmware/hardware combination.';
  $('predict').firstChild.textContent =
      m.diagnostic_only ? 'Test tensor transfer ' : 'Predict digit ';
  $('predict').disabled = busy || !supportsInput(m);
  resetResult();
}
$('model').onchange = selectModel;
$('predict').onclick = async () => {
  if (busy) return;
  busy = true;
  drawing = false;
  $('predict').disabled = true;
  for (const id of ['clear', 'file', 'model', 'backend']) $(id).disabled = true;
  resetResult();
  message('Sending 784 bytes to the board…');
  try {
    // Browser timing includes HTTP; latency_us measures the on-board job.
    const started = performance.now();
    const data = await request(
        '/api/infer/' + encodeURIComponent($('model').value) + '?backend=' + $('backend').value, {
          method: 'POST',
          headers: {'Content-Type': 'application/octet-stream'},
          body: bytes.slice()
        });
    const elapsed = performance.now() - started;
    $('result-backend').textContent = `${data.backend} backend`;
    $('latency').textContent = `${Math.round(data.latency_us / 1000)} ms`;
    $('request-time').textContent = `${elapsed.toFixed(1)} ms`;
    $('request-fps').textContent = elapsed > 0 ? `${(1000 / elapsed).toFixed(2)} FPS` : '—';
    // MAC, tensor and weight-load cycles are fixed for this graph; HTTP/job time varies.
    if (data.accelerator_clock_hz > 0 && Number.isFinite(data.accelerator_cycles))
      $('fpga-time').textContent =
          `${(data.accelerator_cycles * 1e6 / data.accelerator_clock_hz).toFixed(2)} µs`;
    if (data.status === 'diagnostic_only') {
      message('Transfer test completed. This is diagnostic output, not an AI prediction.');
      $('diagnostic').hidden = false;
      $('diagnostic').textContent =
          `CRC32: ${data.values[0].toString(16).padStart(8, '0')}\nPixel sum: ${data.values[1]}`;
    } else if (Array.isArray(data.scores) && Number.isInteger(data.predicted_class)) {
      $('digit').textContent = data.predicted_class;
      const max = Math.max(...data.scores.map(Math.abs), 1e-12);
      document.querySelectorAll('.score').forEach((row, i) => {
        const v = data.scores[i] || 0, bar = row.querySelector('.bar');
        bar.style.width = `${Math.abs(v) / max * 50}%`;
        bar.style.transform = v < 0 ? 'translateX(-100%)' : '';
        row.querySelector('output').textContent = v.toFixed(3);
      });
      const label = expectedLabel === null ?
          '' :
          `MNIST label ${expectedLabel} · predicted ${data.predicted_class}. `;
      message(
          label +
          `Signed Q1.7 logits, not probabilities. Model ${
              data.model_cache_hit ? 'reused' :
                                     'loaded'}. ${data.accelerated_macs || 0} MACs on FPGA; ${
              data.accelerator_cycles || 0} core cycles.`);
    } else
      throw new Error('Unexpected result schema');
  } catch (e) {
    message(
        e.name === 'AbortError' ? 'Request timed out. Check the board and Ethernet link.' :
                                  e.message,
        true);
  } finally {
    busy = false;
    for (const id of ['clear', 'file', 'model', 'backend']) $(id).disabled = false;
    const m = models.find(m => m.id === $('model').value);
    $('predict').disabled = !supportsInput(m);
  }
};
async function health() {
  try {
    const h = await request('/api/health');
    $('network').textContent = h.network_ready ? '● Board online' : '● Network starting';
    $('network').classList.toggle('online', h.network_ready);
  } catch (_) {
    $('network').textContent = '● Board unreachable';
    $('network').classList.remove('online');
  }
}
async function loadModels() {
  try {
    models = (await request('/api/models')).models;
    $('model').replaceChildren();
    for (const m of models) {
      const o = document.createElement('option');
      o.value = m.id;
      o.textContent = m.name;
      $('model').append(o);
    }
    $('model').disabled = false;
    selectModel();
  } catch (e) {
    message('Cannot load models: ' + e.message + '. Reload after checking the board.', true);
  }
}
async function loadExamples() {
  // Labels and pixels are authentic MNIST test data. The expected label is not a prediction.
  try {
    const source = await request('/examples.json');
    for (const example of source.examples) {
      const raw = Uint8Array.from(atob(example.pixels), c => c.charCodeAt(0));
      if (raw.length !== 784) throw new Error('Invalid example size');
      const button = document.createElement('button');
      button.className = 'example secondary';
      button.textContent = String(example.label);
      button.title = `Load authentic MNIST test digit ${example.label}`;
      button.onclick = () => {
        if (busy) return;
        bytes = raw.slice();
        expectedLabel = example.label;
        preview();
        dc.imageSmoothingEnabled = false;
        dc.drawImage($('preview'), 0, 0, 280, 280);
        message(`MNIST test label ${
            example.label}. Original 28×28 pixels are sent without cropping or centering.`);
      };
      $('examples').append(button);
    }
  } catch (e) {
    message('Cannot load MNIST examples: ' + e.message, true);
  }
}
clear();
health();
loadModels();
loadExamples();
setInterval(health, 10000);
