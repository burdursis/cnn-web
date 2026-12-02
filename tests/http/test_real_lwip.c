/* Purpose: Exercise the actual BSP TCP core on virtual interfaces with loss, retransmission, duplicate data and half-close. */
/* Uses the installed AMD lwIP 2.2.0 core and exact BSP lwipopts.h. Virtual IP
 * interfaces replace only Ethernet MMIO; both endpoints use real TCP. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "lwip/init.h"
#include "lwip/ip4.h"
#include "lwip/tcp.h"
#include "lwip/timeouts.h"
#include "lwip/sys.h"
#include "network/http_server.h"
#include "inference/inference.h"
static uint32_t now;
static struct netif board, peer;
static struct pbuf *queue[512];
static unsigned head, tail, dropped_synack, dropped_data, duplicates;
static unsigned drop_synack, drop_data, duplicate_data;
static struct tcp_pcb *client;
static char response[32768];
static size_t received;
static unsigned done, connected;
u32_t sys_now(void) { return now; }
sys_prot_t sys_arch_protect(void) { return 0; }
void sys_arch_unprotect(sys_prot_t p) { (void)p; }
static err_t output(struct netif *n, struct pbuf *p, const ip4_addr_t *destination)
{
    unsigned char header[60];
    (void)n; (void)destination;
    assert(pbuf_copy_partial(p, header, 40, 0) == 40);
    unsigned ihl = (header[0] & 15u) * 4;
    unsigned thl = (header[ihl + 12] >> 4) * 4;
    unsigned from_board = header[ihl] == 0 && header[ihl + 1] == 80;
    unsigned payload = p->tot_len - ihl - thl;
    if (getenv("TCP_TRACE")) fprintf(stderr, "%lu %u:%u -> %u:%u flags=%02x bytes=%u\n", (unsigned long)now,
        header[15], (header[ihl] << 8) | header[ihl + 1], header[19],
        (header[ihl + 2] << 8) | header[ihl + 3], header[ihl + 13], payload);
    if (from_board && (header[ihl + 13] & 0x12) == 0x12 && drop_synack) {
        drop_synack = 0; ++dropped_synack; return ERR_OK;
    }
    if (from_board && payload && drop_data) {
        drop_data = 0; ++dropped_data; return ERR_OK;
    }
    unsigned copies = 1;
    if (from_board && payload && duplicate_data) { copies = 2; duplicate_data = 0; ++duplicates; }
    for (unsigned i = 0; i < copies; ++i) {
        unsigned next = (tail + 1) % 512; assert(next != head);
        queue[tail] = pbuf_alloc(PBUF_RAW, p->tot_len, PBUF_RAM); assert(queue[tail]);
        assert(pbuf_copy(queue[tail], p) == ERR_OK); tail = next;
    }
    return ERR_OK;
}
static err_t net_init(struct netif *n)
{
    n->name[0] = 'v'; n->name[1] = 'n'; n->mtu = 1500; n->output = output;
    n->flags = NETIF_FLAG_LINK_UP; return ERR_OK;
}
static void pump(void)
{
    for (unsigned steps = 0; head != tail; ++steps) {
        assert(steps < 1000);
        struct pbuf *p = queue[head]; head = (head + 1) % 512;
        unsigned char header[20]; pbuf_copy_partial(p, header, 20, 0);
        struct netif *target = header[19] == 50 ? &board : &peer;
        assert(ip4_input(p, target) == ERR_OK);
    }
}
static void error_cb(void *arg, err_t e) { (void)arg; fprintf(stderr, "client error %d\n", e); assert(0); }
static err_t recv_cb(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t e)
{
    (void)arg; assert(e == ERR_OK);
    if (!p) {
        tcp_arg(pcb, NULL); tcp_recv(pcb, NULL); tcp_err(pcb, NULL);
        assert(tcp_close(pcb) == ERR_OK); client = NULL; done = 1; return ERR_OK;
    }
    assert(received + p->tot_len < sizeof response);
    assert(pbuf_copy_partial(p, response + received, p->tot_len, 0) == p->tot_len);
    received += p->tot_len; response[received] = 0;
    tcp_recved(pcb, p->tot_len); pbuf_free(p); return ERR_OK;
}
static err_t connected_cb(void *arg, struct tcp_pcb *pcb, err_t e)
{
    (void)arg; (void)pcb; assert(e == ERR_OK); connected = 1; return ERR_OK;
}
static void tick(void)
{
    now += 10; sys_check_timeouts(); pump(); http_server_step(now, 1); pump();
}
static void run_request(const void *data, size_t size, unsigned half_close)
{
    ip_addr_t remote;
    IP4_ADDR(&remote, 192, 168, 1, 50);
    done = connected = 0; received = 0; response[0] = 0;
    client = tcp_new_ip_type(IPADDR_TYPE_V4); assert(client);
    assert(tcp_bind(client, netif_ip_addr4(&peer), 0) == ERR_OK);
    tcp_recv(client, recv_cb); tcp_err(client, error_cb);
    assert(tcp_connect(client, &remote, 80, connected_cb) == ERR_OK);
    for (unsigned i = 0; !connected && i < 2000; ++i) tick();
    assert(connected);
    /* Deliberately emit separate request segments, including binary data. */
    const unsigned char *bytes = data;
    for (size_t offset = 0; offset < size;) {
        size_t n = size - offset; if (n > 53) n = 53;
        assert(tcp_write(client, bytes + offset, (u16_t)n, TCP_WRITE_FLAG_COPY) == ERR_OK);
        assert(tcp_output(client) == ERR_OK); offset += n; tick();
    }
    if (half_close && client) assert(tcp_shutdown(client, 0, 1) == ERR_OK);
    for (unsigned i = 0; !done && i < 2000; ++i) tick();
    assert(done);
    const char *body = strstr(response, "\r\n\r\n"), *length = strstr(response, "Content-Length: ");
    assert(body && length);
    assert(strtoul(length + 16, NULL, 10) == received - (size_t)(body + 4 - response));
    for (unsigned i = 0; i < 60; ++i) tick();
}
int main(void)
{
    ip4_addr_t ip, mask, gw;
    IP4_ADDR(&mask, 255,255,255,0); IP4_ADDR(&gw, 192,168,1,1);
    lwip_init(); ai_init();
    IP4_ADDR(&ip, 192,168,1,50); assert(netif_add(&board, &ip, &mask, &gw, NULL, net_init, ip4_input));
    netif_set_up(&board); netif_set_default(&board);
    IP4_ADDR(&ip, 192,168,1,10); assert(netif_add(&peer, &ip, &mask, &gw, NULL, net_init, ip4_input)); netif_set_up(&peer);
    assert(http_server_start(80) == ERR_OK);
    const char *get = "GET /api/health HTTP/1.1\r\nHost: board\r\n\r\n";
    drop_synack = drop_data = duplicate_data = 1;
    run_request(get, strlen(get), 1);
    assert(strstr(response, "200 OK") && strstr(response, "network_ready"));
    assert(dropped_synack == 1 && dropped_data == 1 && duplicates == 1);
    for (unsigned i = 0; i < 100; ++i) {
        run_request(get, strlen(get), i & 1); assert(strstr(response, "200 OK"));
    }
    unsigned char post[1200];
    int h = sprintf((char *)post, "POST /api/infer/tensor-diagnostic HTTP/1.1\r\nHost: board\r\nContent-Type: application/octet-stream\r\nContent-Length: 784\r\n\r\n");
    for (unsigned i = 0; i < 784; ++i) post[h + i] = (uint8_t)i;
    run_request(post, (size_t)h + 784, 1);
    assert(strstr(response, "diagnostic_only") && strstr(response, "3691848934,98040"));
    const char *page = "GET /app.js HTTP/1.1\r\nHost: board\r\n\r\n";
    run_request(page, strlen(page), 0); assert(strstr(response, "200 OK") && received > 5000);
    fprintf(stderr, "real lwIP 2.2.0: SYN/data retransmission, duplicate suppression, ACK, half-close, 100 repeats, binary transfer, multi-window resource passed\n");
    return 0;
}
