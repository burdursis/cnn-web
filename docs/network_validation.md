# Network inspection and acceptance procedure

The active target is the boot design, not the earlier BRAM UART target. The
saved BD and `hardware/scripts/boot/add_boot_hardware.tcl` wire EthernetLite's
interrupt directly to the single-input AXI INTC. The generated SDT BSP identifies
EthernetLite at 0x40e00000, interrupt 0, parent 0x41200001; INTC is 0x41200000.
MDIO is enabled, TX/RX ping-pong enabled. The MAC is set by XEmacLite_SetMacAddress
inside xemac_add's adapter initialization. SDT XSetupInterruptSystem installs
XEmacLite_InterruptHandler and enables the controller/CPU interrupt path.
The adapter's RX ISR allocates/queues pbufs; xemacif_input dispatches them in the
main loop. No application calls XEmacLite_Recv or creates a competing RX path.

The actual generated lwipopts.h has NO_SYS=1, NO_SYS_NO_TIMERS=0, LWIP_DHCP=0,
LWIP_TCP=1, TCP_MSS=1460, TCP_SND_BUF=8192, TCP_WND=2048, MEM_SIZE=131072,
PBUF_POOL_SIZE=256 and MEMP_NUM_TCP_PCB=32. It enables IPv4/ICMP/ARP and software
checksums. The preserved build script explicitly enables timers. network_step
calls xemacif_input and **sys_check_timeouts only**. sys_now reads boot GPIO's
millisecond counter at 0x40000008, generated from the existing 100 MHz clock.
There is no separate tcp_fasttmr/tcp_slowtmr flag scheme, xiltimer callback or
second ARP timer. Timer arithmetic is wrap-safe.

The DDR linker window remains 0x80000000–0x87ffffff, with a 1 MiB heap and 64 KiB
stack. BRAM remains owned by the bootloader and its forwarding vectors. Startup
still checks CRT data/BSS and a 1,024-word DDR scratch region. The inspected XSA
maps both instruction/data AXI to DDR. MicroBlaze USE_ICACHE and USE_DCACHE are
both zero in the preserved boot BSP. The isolated [AI64 build](../hardware/accelerator/docs/bringup.md)
enables a 4 KiB instruction cache over DDR, with M_AXI_IC as its instruction
path; its data cache remains off. EthernetLite copies frames through MMIO; it
does not DMA into application buffers. The PIO accelerator also performs no
DMA. No data-cache maintenance is needed in either current path. Future DMA
requirements are specified in the accelerator proposal.

network_ready reports initialized/up/IP-assigned and the adapter's link flag.
The adapter sets that flag during initialization; it is **not a live MDIO link
monitor**. Browser fetch success is the end-to-end liveness observation. PHY
status can be independently sampled with the existing phy_status.tcl. Avoid
adding a blocking MDIO auto-negotiation loop to TCP callbacks.

The preserved vendor adapter emits compiler warnings (pointer types in its link
poll helper, generated topology conversion, unused SDT variables). Application
sources compile with Wall/Wextra. No generated BSP driver was patched here.

Physical testing also identified truncation in the installed newlib strcpy's
aligned tail path: GET became G and /api/health became /api/heal in DDR while the
original receive header remained intact. That library routine uses reordered
word loads and pcmpbf; the current CPU/compiler configuration disables reorder
instructions. The parser now uses validated explicit-length memcpy instead, and
strcpy is absent from the final ELF. That parser fix did not change CPU features
or Ethernet RTL; the later AI64 instruction-cache addition is described above.

## Target checks

Use the commissioned hardware, connect a peer on the same subnet and capture
UART at 115200 8N1. Close other serial readers.

```sh
ping -c 5 192.168.1.50
ip neigh show 192.168.1.50
curl --http1.1 --fail http://192.168.1.50/api/health
curl --http1.1 --fail http://192.168.1.50/api/models
python3 tools/test_http_board.py --report build/http-board-results.json
# On matched AI64 hardware/firmware:
python3 tools/test_http_board.py --mnist --report build/accelerator/http-board-results.json
python3 tools/test_mnist_board.py
xsdb firmware/scripts/boot/phy_status.tcl
```

Expect MAC 02:12:34:56:78:9a, PHY 0007:C0F1, link=1. Check startup DDR2 TEST PASS,
HTTP READY, APPLICATION BOOT OK. A browser must load the page and all local assets.
Draw a stroke, inspect preview, select Tensor integrity test, and send it. Inspect
the 784-byte request in browser developer tools if desired. The hardware test
independently compares CRC32/sum of a known binary ramp including zero bytes,
tests split headers/body, half-close, validation failures, repeated connections,
slow uploads, disconnects, and concurrent health/diagnostic requests.

`make http-lwip-test` additionally compiles the production server against the
**actual generated AMD lwIP 2.2.0 core/configuration** with virtual IP interfaces
and a simulated clock. It drops a SYN-ACK and a data segment, duplicates another,
tests ACK/FIN processing, half-closes, 100 repeated connections, binary transfers
and multi-window static assets under ASan/UBSan. Host-only interrupt guards are
no-ops because this harness is single-threaded. This validates protocol logic,
not Ethernet IRQ timing, PHY wiring or physical packet loss on the board.

To test retransmission on hardware, capture TCP with Wireshark/tcpdump on the
peer and temporarily impair **only the lab interface** using an operator-chosen
traffic-control rule. Do not apply traffic shaping to a shared interface without
review. Record retransmits, cumulative ACKs and clean FIN/ACK closure. Capture
100+ requests and look for unexpected RSTs. Hardware power-up, stored-image boot
and timing closure remain separate acceptance items when deploying a new MCS.
