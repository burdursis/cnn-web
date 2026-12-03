# Embedded HTTP application

The QSPI DDR application in `firmware/apps/ddr_firmware/src` now contains the
HTTP server. The original BRAM UART application remains available. No Ethernet
RTL, PHY timing, DDR settings, flash format or loader interface was changed.

## Build and run

```sh
make web-assets                    # after editing HTML/CSS/JS
make http-test                     # GCC, ASan + UBSan; no BSP needed
make boot-test                     # existing boot compatibility tests
make boot AMD_ROOT=/path/to/2025.2  # builds platform, apps and combined image
make http-lwip-test                # uses generated BSP's actual TCP core
make http-browser-test             # offline Chrome/Chromium UI and pixel tests
python3 tests/test_browser.py --width 390
python3 tests/test_live_browser.py --mnist  # running matched AI64 board
```

`make boot` builds and packs artifacts; it does not program the device.
The firmware is `build/boot/current/ddr_firmware.elf`. The combined flash image
is `build/boot/current/nexys_a7.mcs`; existing provisioning commands remain in
[boot architecture](boot_architecture.md). Generated files stay in ignored build/.
The deterministic, generated **text source** `web/web_resources.c` is committed
so the established Vitis import/build needs no extra generator or Python on target.
`tools/embed_web.py --check` prevents stale assets in host testing. Assets have a
32 KiB combined budget. Rerun `make web-assets` before building changed web files.

On an already commissioned, running QSPI design with its BRAM interrupt veneers
enabled, use the volatile application download below. This restarts the DDR CRT
and replaces DDR contents; it requires calibrated DDR and the normal
boot handoff. It is unsuitable for the old BRAM-only hello design. It does not
write flash or replace the hardware. A power cycle restores the stored firmware.

```sh
xsdb firmware/scripts/download_http.tcl build/boot/current/ddr_firmware.elf
python3 tools/test_http_board.py --report build/http-board-results.json
```

For the separate matched FPGA inference bitstream/ELF and volatile deployment,
see [AI64 bring-up](../hardware/accelerator/docs/bringup.md). The preserved
`make boot` hardware does not include the accelerator.

Open `http://192.168.1.50`. Defaults are /24, gateway 192.168.1.1, port 80,
MAC 02:12:34:56:78:9a. `network/network.h` groups build-time settings. Override
`NETWORK_IPV4`, `NETWORK_MASK`, `NETWORK_GATEWAY`, `NETWORK_MAC`, `HTTP_PORT` as C
definitions or edit those defaults and rebuild. An imported application's CMake
also accepts `APP_DEFINITIONS`, a semicolon-separated list, for example
`NETWORK_IPV4=192,168,2,50;HTTP_PORT=8080`. The normal boot build uses the header
defaults. Use a LAN without an address conflict. The UI uses same-origin requests.

## Protocol and memory limits

HTTP/1.1 GET and POST, a required Host header, origin-form paths up to 127 bytes,
one request per connection, `Connection: close`. POST requires an unsigned decimal
Content-Length. Duplicate lengths, malformed headers, excess body bytes and
pipelined requests received before dispatch are rejected. Transfer-Encoding and
Expect are explicitly rejected (501 and 417); there is no chunked decoding or
100-continue support. Later pipelined bytes are drained and the connection closes
after the first response. Clients must send a new request on a new connection.

| Resource | Bound |
|---|---|
| Application connection slots | 4 |
| Headers per request | 2,048 bytes |
| Binary body per request | 4,096 bytes |
| Dynamic JSON per connection | 4,096 bytes |
| Response header per connection | 384 bytes |
| Inference jobs | 2 |
| Output per job | 256 bytes |
| Receive idle / absolute receive deadline | 5 / 15 seconds |
| Response ACK idle deadline | 15 seconds |
| Backend job deadline | 5 seconds |

All application pools are static and linker-owned in DDR. No HTTP/runtime malloc.
lwIP uses the BSP's fixed heap/pools and bounded PCB/segment counts. These are
separate from the four application slots; TCP TIME_WAIT can outlive a released
slot. At saturation, new accepted connections are reset, so clients should retry.

The parser accepts arbitrary input slices, including binary zero bytes. Receive
callbacks walk pbuf chains, call tcp_recved exactly once with tot_len and free
each received chain once. They only parse/copy. Routes and jobs run in the main
loop. Peer half-close still permits a response; premature EOF produces 400.
Fatal TCP errors cancel jobs and release slots without accessing a freed PCB.

TX uses TCP_WRITE_FLAG_COPY, at most four writes of at most 1,460 bytes per
invocation. Offsets advance only on successful tcp_write. ERR_MEM preserves
state; tcp_sent, tcp_poll and the main loop retry. Only acknowledged bytes reset
the TX deadline. Normal close waits for all response bytes to be ACKed and is
**deferred to the main loop**, after lwIP finishes delivering co-arriving data
and FIN. Calling close from sent would race FIN receive-window accounting in
this BSP. ERR_MEM from close restores callbacks for retry. Deadline expiry aborts.

## REST contract

| Method / path | Response |
|---|---|
| GET / | Self-contained local application; CSS/JS served from firmware |
| GET /api/health | Firmware ID, status, hardware-counter uptime_ms, network_ready |
| GET /api/models | Models, transport types, tensors, backend capabilities |
| GET /api/models/{id} | One model's metadata; 404 for unknown ID |
| POST /api/infer/{id} | Raw application/octet-stream body; exact descriptor size |

Inference optionally accepts `?backend=auto`, `cpu` or `fpga`. Routes do not select
model-specific implementations. Registry/backend selection does that. Unknown
model is 404, wrong media type 415, tensor size mismatch 422, unsupported backend
or unavailable model 503, full scheduler 503, backend deadline 504, backend failure
500. JSON errors contain a stable `error` string. Method mismatch returns 405.

On the matched AI64 build, MNIST returns the predicted class, ten signed INT8
`values`, dequantized `scores`, `score_semantics: logits`, backend/latency and
actual `accelerated_macs: 281640`, `accelerator_cycles: 204086`, `mac_cycles: 9644`,
`operator_cycles: 172322`, `model_load_cycles: 22120`, and
`accelerator_clock_hz: 100000000`. Execution placement
is `fpga-local-tensors`. The resident-model ABI 0.2 also reports `model_cache_hit`,
`model_upload_words` and `bias_upload_words`: startup uploads 11,060/60 words
before HTTP listens, so even the first normal inference uploads zero. A lost
or mismatched cache tag triggers a safe reload on the next request. See
[resident parameters](../hardware/accelerator/docs/resident_model.md).
Explicit MNIST CPU requests and builds against the
preserved non-accelerator BSP return 503 unsupported. The separate
`tensor-diagnostic` returns `status: diagnostic_only`, backend, latency, a generic
output tensor and `values: [CRC32, pixel_sum]`.
CRC32 is IEEE reflected polynomial 0xedb88320, initial/final XOR 0xffffffff.
It never returns predicted_class or scores. For the deterministic ramp
`bytes(i & 255 for i in range(784))`, values are `[3691848934, 98040]`.

Latency is elapsed cooperative-job time, including scheduling, measured with a
1 ms timer and reported in microsecond units. It is not a high-resolution kernel
benchmark; metadata reports `latency_resolution_us: 1000`. Uptime counts from
hardware reset, including loader startup, wraps after approximately 49.7 days.

## Browser and preprocessing

The canvas supports pointer events (mouse/touch), clear, file upload, preview,
model/backend selection, error messages, latency and classification score bars.
The result panel separates on-board inference time, active FPGA compute time,
HTTP-inclusive browser request time and equivalent FPS (1 / current request
duration). This FPS value is not a sustained batch benchmark. FPGA compute time
uses the clock frequency returned by the backend; CPU diagnostics show a dash.
The integrity model is clearly labeled. No CDN, npm, service or external font.

`web/preprocess.js` uses the following drawing/other-image convenience convention
(the diagnostic model retains preprocessing ID **mnist-u8-v1**):

1. Composite RGBA uploads on white; Rec.601 grayscale (0.299 R + 0.587 G + 0.114 B).
2. Mean border intensity >=128 identifies light paper and is inverted on upload.
   Drawing already uses white strokes on black and is not auto-inverted.
3. Find the bounding box of pixels >20, scale its longest side to 20 pixels using
   bilinear center sampling, preserve aspect ratio, round intensities to uint8.
4. Translate the intensity center of mass to (13.5,13.5) on a zero-filled 28×28
   image; clip at boundaries. Blank input remains zero. No contrast stretching.
5. Send exactly 784 row-major NHWC uint8 bytes. UI preview displays those exact
   bytes. Real-value convention is byte/255; bytes themselves are unnormalized.

This heuristic is for a single digit on a plain background, not arbitrary photos.
Files are limited to 8 MB / 16 megapixels by the browser application. The pretrained backend uses **mnist-lenet5-u8-q17-v1**. Authentic presets bypass
all transformations and send the imported raw pixels exactly. Native 28x28 uploads
preserve pixel positions after grayscale/polarity handling. The adapter maps
raw pixels to internal Q1.7 with `(127*p+127)/255`; drawing centering is a UI
convenience, not a claimed step in the original MNIST training pipeline.
Pixel tests cover blank inputs, polarity, centering, resizing, grayscale,
translation, transparency and deterministic byte values. Browser tests also
exercise actual image decoding and file upload.

Use only on a trusted, isolated local network. There is no authentication, TLS,
CSRF token or Internet hardening. Do not expose port 80 directly to the Internet.
