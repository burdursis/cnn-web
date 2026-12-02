# Embedded HTTP / inference acceptance — 2 December 2026

This records the original accepted HTTP/diagnostic firmware. Subsequent
[AI64 implementation and verification](../hardware/accelerator/docs/bringup.md)
add actual pretrained FPGA inference and authentic browser presets in an isolated
build. This report's artifact hashes and hardware results apply only to the
original diagnostic build below.

M1–M4 implemented and tested on the Nexys A7-100T. The device serves
**http://192.168.1.50** from the final DDR application. MNIST recognition is
unavailable in this build because trained weights were not integrated. The working
CPU backend is a separately labeled tensor integrity diagnostic. No accelerator
RTL or hardware-map change was made. The ABI 1.0 documents are a proposal.

## Build and artifact identity

Vivado/Vitis **2025.2**, release **build/boot/release-9hys1phf**. `make boot`
successfully built the standalone lwIP 2.2.0 platform, both applications, BRAM
embedding and the combined MCS; the existing ELF/flash-layout validators passed.
It reused the validated hardware-gfm3klwy routed design. No new synthesis or
timing-closure claim is made for this software-only change.

| Artifact | SHA-256 |
|---|---|
| routed XSA | `6947b2b218205815ab2eb7d3d93c85a1b9ed9a35b2d1be90138eec086226fef8` |
| ddr_firmware.elf (loaded on board) | `0cd2a856481b9c65c90cd6b8cd57de37be4008e7b5806262553863dc1f505148` |
| application.img | `8c4ad4e2b752a663a892d52cd0dbf3bda4b5f21aeba90e852327850d526326cb` |
| nexys_a7.mcs (built, not programmed) | `c29f33a595d284888277364873aaa7108031ea2033890bb8f18ac81cf6333a37` |

DDR ELF size: text 155,596, initialized data 2,096, BSS/reserved heap/stack
1,832,384 bytes; total 1,990,076 bytes, within the 128 MiB DDR aperture.
Loader footprint including its stack is 10,176 / 131,072 BRAM bytes. The four
web assets total 15,083 bytes. Application sources build with Wall/Wextra;
preserved AMD BSP warnings are described in network_validation.md.

The final ELF was loaded using `firmware/scripts/download_http.tcl` into volatile
DDR on an already commissioned QSPI design. BRAM loader veneers remained in use.
The successful download instruction-stepped the reset branch/first CRT setup
before full-speed execution. **QSPI flash was not programmed.** A power cycle
returns to the previous stored application. The new MCS is ready for a separately
authorized provisioning operation; cold boot of this new MCS was not tested.

## Executed host checks

| Check | Result / evidence under build/ |
|---|---|
| Production parser, API, runtime and RAW callback harness, GCC C11 with Wall/Wextra/Werror/pedantic, ASan + UBSan | Passed. Every two-way split of a binary request, bytewise parsing, 128 randomized chunkings, oversized headers/body, invalid/duplicate/overflowing Content-Length, missing Host/length, transfer coding/Expect rejection, pipelining, tensor dimensions/types/overflow, unknown model/backend, unavailable MNIST, scheduler capacity, cancel/deadline wrap, backend output-size failure, JSON parsing and independent zlib CRC. `http-host-tests.log` |
| RAW TCP lifecycle/error injection | Passed. Chained pbuf ownership, receive window credit, four-slot saturation, peer FIN/reset, partial request EOF, idle deadlines, zero send space, tcp_write/output/close ERR_MEM retries, tcp_sent/poll progress, slow ACK timeout, 100 repeats and health during a running job. `http-host-tests.log` |
| Actual AMD lwIP 2.2.0 core with the generated BSP lwipopts, virtual IP interfaces, ASan + UBSan | Passed. Dropped SYN-ACK and data segment recover, duplicate data suppressed, ACK/FIN/half-close behavior, 100 repeated connections, split binary transfer and multi-window resource delivery. `http-host-tests.log` |
| Existing boot compatibility suite | All six tests passed. `http-boot-tests.log` |
| Offline actual Chromium fixture | Passed preprocessing conventions, blank inputs, polarity, grayscale/alpha, resize, centering/translation and deterministic bytes; UI model/health/error/POST/upload flows. Desktop and 390-pixel fixture runs passed. `http-browser-tests.log`, `http-web-tests/` |
| Asset freshness, Python syntax and Git whitespace checks | Passed `tools/embed_web.py --check`, py_compile and git diff --check |

LeakSanitizer is disabled because it cannot run under the environment's ptrace
sandbox; AddressSanitizer and UndefinedBehaviorSanitizer remain enabled. The
application pools and the simulated lwIP allocator use static bounded storage.

## Executed physical-board checks

Lab setup: a peer on the configured board subnet, using the documented
example board IP/MAC defaults. UART: 115200 8N1 on an operator-selected device. LAN8720A at PHY address 1,
ID 0007:C0F1, BMSR 782D, link=1. Existing MDIO script sampled the physical PHY.

| Acceptance criterion | Observed result / evidence under build/ |
|---|---|
| 1. Ping | Five of five responses, correct ARP/MAC. `http-board-ping.log`, `http-board-neighbor.log`, `http-board-phy.log` |
| 2. Browser loads board URL | Actual Chromium loaded the FPGA's HTML/CSS/JS and registry with no external resources. Desktop 1120 and mobile 390 widths had no horizontal overflow. `http-live-browser-test.log`, `http-live-browser/board-1120.png`, `board-390.png` |
| 3. Health JSON | HTTP 200, firmware embedded-ai/1, positive hardware-counter uptime, network_ready=true. Bytewise headers and TCP half-close also passed. `http-board-results.json` |
| 4. Models and tensor metadata | MNIST unavailable; integrity model available on CPU; FPGA backend explicitly unavailable. MNIST input metadata reports 784 bytes. `http-board-tests.log` |
| 5. Browser sends tensor | Actual browser mouse and touch drawing, clear, file decode/upload, exact preview, and raw 784-byte diagnostic POST passed. `http-live-browser-test.log` |
| 6. Exact received bytes | Split binary ramp containing zero bytes returned CRC32=3691848934 and sum=98040, independently computed by Python zlib. Browser separately computed CRC32/sum from uploaded-image preview pixels and matched FPGA output. `http-board-results.json`, `http-live-browser-test.log` |
| 7. Repeat/cleanup behavior | 100 repeated binary POSTs completed with exact checksums and clean EOF. Partial uploads, mid-body disconnect and parallel traffic did not hang the stack. `http-board-tests.log` |
| 8. Genuine result policy | Valid real-MNIST POST returned 503 unsupported, no invented digit or scores. Diagnostic responses are labeled diagnostic_only and contain no predicted_class. Unknown model, unavailable FPGA, wrong tensor length and content type errors passed. `http-board-tests.log`, browser test |
| 9. Backend/network concurrency | Concurrent diagnostic jobs and health requests passed; health also completed while two uploads remained incomplete. CPU diagnostic is cooperatively sliced. No real CNN responsiveness claim is made. `http-board-tests.log` |

Final UART log contains DDR application entered, DDR2 TEST PASS,
auto-negotiated link speed: 100, lwIP 192.168.1.50 port 80, HTTP READY and
APPLICATION BOOT OK. `http-board-uart.log`, `http-board-download.log`.

Final debugger cleanup removed the temporary software breakpoint installed at
BRAM reset during diagnosis and restored the original `B8080050` instruction.
The application then returned HTTP 200 / network_ready=true again. No flash
write or board reset was issued for this cleanup. `http-debug-cleanup.log`,
`http-health.json`.

Two issues were corrected from execution evidence: closing inside tcp_sent raced
lwIP's co-arriving FIN bookkeeping (fixed by main-loop close), and the installed
MicroBlaze newlib strcpy truncated aligned strings on target (fixed with validated
explicit-length copies; no strcpy remains in the ELF). Regressions run against
the real TCP core and physical endpoints respectively.

## Boundaries and remaining work

- M5: no weights or labeled MNIST test vectors were available. Integration steps
  and required validation are in inference_architecture.md. Digit accuracy is
  unmeasured; this release does not recognize digits.
- Accelerator architecture/register/command specifications are complete as a
  **proposal**. FPGA backend capability mask stays zero. No accelerator RTL,
  bitstream modification, DMA execution or performance/resource claim is included.
  Further accelerator implementation is at the requested approval boundary.
- New-image flash provisioning/cold boot, forced physical TCP packet-loss tests
  and long-duration endurance were not executed. TCP loss/retransmission was
  exercised on the host using the exact BSP TCP core/configuration.
- network_ready uses the adapter's startup link flag, not continuous physical
  link sampling. The browser's fetch status and the separate PHY test provide
  independent liveness observations. Latency has 1 ms resolution.

All evidence files and binary artifacts are generated under ignored build/ and
are not committed. Reproduction commands and limits are in http_server.md and
network_validation.md; the report above preserves the observed results and hashes.
