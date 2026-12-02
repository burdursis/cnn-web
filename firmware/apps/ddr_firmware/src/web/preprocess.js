/* mnist-u8-v1: RGBA composited over white, Rec.601 grayscale. For uploads,
 * border mean >=128 means light paper (invert); otherwise preserve white ink.
 * Crop >20 intensity, scale longest side to 20, bilinear sample, translate
 * intensity center of mass to (13.5,13.5), zero-pad; no contrast stretch.
 * Output bytes are the exact unnormalized NHWC uint8 tensor (scale=1/255). */
(function(root) {
'use strict';
function tensor(rgba, width, height, upload, preserve28 = false) {
  if (width < 1 || height < 1 || width * height > 16000000 || rgba.length !== width * height * 4)
    throw new Error('Unsupported image dimensions');
  const gray = new Float32Array(width * height);
  let border = 0, count = 0;
  for (let y = 0; y < height; y++)
    for (let x = 0; x < width; x++) {
      const i = y * width + x, k = i * 4, alpha = rgba[k + 3] / 255;
      gray[i] =
          alpha * (.299 * rgba[k] + .587 * rgba[k + 1] + .114 * rgba[k + 2]) + (1 - alpha) * 255;
      if (x === 0 || y === 0 || x === width - 1 || y === height - 1) {
        border += gray[i];
        count++;
      }
    }
  if (upload && border / count >= 128)
    for (let i = 0; i < gray.length; i++) gray[i] = 255 - gray[i];
  if (preserve28 && width === 28 && height === 28) return Uint8Array.from(gray, v => Math.round(v));
  let x0 = width, y0 = height, x1 = -1, y1 = -1;
  for (let y = 0; y < height; y++)
    for (let x = 0; x < width; x++)
      if (gray[y * width + x] > 20) {
        x0 = Math.min(x0, x);
        y0 = Math.min(y0, y);
        x1 = Math.max(x1, x);
        y1 = Math.max(y1, y);
      }
  const out = new Uint8Array(784);
  if (x1 < x0) return out;
  const sw = x1 - x0 + 1, sh = y1 - y0 + 1, scale = 20 / Math.max(sw, sh);
  const dw = Math.max(1, Math.round(sw * scale)), dh = Math.max(1, Math.round(sh * scale));
  const small = new Uint8Array(dw * dh);
  let mass = 0, mx = 0, my = 0;
  function sample(x, y) {
    x = Math.max(x0, Math.min(x1, x));
    y = Math.max(y0, Math.min(y1, y));
    const a = Math.floor(x), b = Math.floor(y), fx = x - a, fy = y - b;
    const at = (xx, yy) => gray[Math.min(y1, yy) * width + Math.min(x1, xx)];
    return (1 - fy) * ((1 - fx) * at(a, b) + fx * at(a + 1, b)) +
        fy * ((1 - fx) * at(a, b + 1) + fx * at(a + 1, b + 1));
  }
  for (let y = 0; y < dh; y++)
    for (let x = 0; x < dw; x++) {
      const v = Math.round(sample(x0 + (x + .5) * sw / dw - .5, y0 + (y + .5) * sh / dh - .5));
      small[y * dw + x] = v;
      mass += v;
      mx += x * v;
      my += y * v;
    }
  if (!mass) return out;
  const ox = Math.round(13.5 - mx / mass), oy = Math.round(13.5 - my / mass);
  for (let y = 0; y < dh; y++)
    for (let x = 0; x < dw; x++) {
      const px = x + ox, py = y + oy;
      if (px >= 0 && px < 28 && py >= 0 && py < 28) out[py * 28 + px] = small[y * dw + x];
    }
  return out;
}
root.MnistPreprocess = {tensor};
})(globalThis);
