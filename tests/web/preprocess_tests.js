// Purpose: Deterministic pixel-level preprocessing checks for polarity, centering, interpolation, alpha and exact output bytes.
/* Executed in an actual browser by tests/test_browser.py. */
function testPreprocess() {
  function check(ok, msg) { if (!ok) throw new Error(msg); }
  function image(w, h, background, ink, rect) {
    const p = new Uint8ClampedArray(w * h * 4);
    for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
      const v = rect && x >= rect[0] && y >= rect[1] && x < rect[2] && y < rect[3] ? ink : background;
      p.set([v, v, v, 255], (y * w + x) * 4);
    }
    return p;
  }
  const t = MnistPreprocess.tensor;
  const black = t(image(32, 32, 0), 32, 32, false);
  check(black.length === 784 && black.every(v => v === 0), 'blank canvas');
  check(t(image(32, 32, 255), 32, 32, true).every(v => v === 0), 'blank paper');
  const rect = [5, 8, 10, 25];
  const whiteInk = t(image(40, 40, 0, 255, rect), 40, 40, true);
  const blackInk = t(image(40, 40, 255, 0, rect), 40, 40, true);
  check(whiteInk.every((v, i) => v === blackInk[i]), 'upload polarity equivalence');
  let sum = 0, mx = 0, my = 0, x0 = 28, x1 = -1, y0 = 28, y1 = -1;
  whiteInk.forEach((v, i) => {
    const x = i % 28, y = Math.floor(i / 28); sum += v; mx += x * v; my += y * v;
    if (v) { x0 = Math.min(x0, x); x1 = Math.max(x1, x); y0 = Math.min(y0, y); y1 = Math.max(y1, y); }
  });
  check(Math.abs(mx / sum - 13.5) <= .5 && Math.abs(my / sum - 13.5) <= .5, 'center of mass');
  check(y1 - y0 + 1 === 20 && x1 - x0 + 1 <= 20, '20-pixel bounding box');
  const shifted = t(image(40, 40, 0, 255, [25, 18, 30, 35]), 40, 40, false);
  check(shifted.every((v, i) => v === whiteInk[i]), 'translation invariance');
  const gray = t(image(30, 30, 0, 100, [8, 8, 18, 18]), 30, 30, false);
  check(Math.max(...gray) === 100, 'no contrast stretch or byte normalization');
  const transparent = new Uint8ClampedArray(20 * 20 * 4);
  check(t(transparent, 20, 20, true).every(v => v === 0), 'transparent paper composites white');
  let rejected = false; try { t(new Uint8Array(4), 0, 1, false); } catch (_) { rejected = true; }
  check(rejected, 'invalid dimensions');
  return 'preprocessing: blank/polarity/centering/resize/grayscale/alpha/determinism passed';
}
