/* Purpose: Host harness for the production parser, runtime, routes and RAW TCP callbacks, including ownership and error paths. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "network/http_parser.h"
#include "network/http_server.h"
#include "api/api_routes.h"
#include "inference/backend.h"
#include "inference/model_registry.h"
#include "lwip/tcp.h"
static uint32_t clock_ms;
static unsigned frees;
static struct tcp_pcb listening;
uint32_t sys_now(void) { return clock_ms; }
struct tcp_pcb *tcp_new_ip_type(int type) { (void)type; return &listening; }
err_t tcp_bind(struct tcp_pcb *p, const void *ip, u16_t port) { (void)p; (void)ip; assert(port == 80); return ERR_OK; }
struct tcp_pcb *tcp_listen_with_backlog_and_err(struct tcp_pcb *p, u8_t n, err_t *e) { assert(n == 4); *e = ERR_OK; return p; }
void tcp_accept(struct tcp_pcb *p, err_t (*cb)(void *, struct tcp_pcb *, err_t)) { p->accept = cb; }
void tcp_arg(struct tcp_pcb *p, void *arg) { p->arg = arg; }
void tcp_recv(struct tcp_pcb *p, err_t (*cb)(void *, struct tcp_pcb *, struct pbuf *, err_t)) { p->recv = cb; }
void tcp_sent(struct tcp_pcb *p, err_t (*cb)(void *, struct tcp_pcb *, u16_t)) { p->sent = cb; }
void tcp_err(struct tcp_pcb *p, void (*cb)(void *, err_t)) { p->error = cb; }
void tcp_poll(struct tcp_pcb *p, err_t (*cb)(void *, struct tcp_pcb *), u8_t n) { (void)n; p->poll = cb; }
u16_t tcp_sndbuf(struct tcp_pcb *p) { return p->space; }
err_t tcp_write(struct tcp_pcb *p, const void *data, u16_t n, u8_t flags)
{
    assert(flags == TCP_WRITE_FLAG_COPY && !p->closed && !p->aborted);
    if (p->write_fail) { --p->write_fail; return ERR_MEM; }
    assert(p->used + n < sizeof p->wire && n <= p->space);
    memcpy(p->wire + p->used, data, n); p->used += n; return ERR_OK;
}
err_t tcp_output(struct tcp_pcb *p) { if (p->output_fail) { --p->output_fail; return ERR_MEM; } return ERR_OK; }
err_t tcp_close(struct tcp_pcb *p)
{
    if (p->close_fail) { --p->close_fail; return ERR_MEM; }
    assert(!p->arg && !p->recv && !p->sent && !p->poll && !p->error);
    p->closed = 1; return ERR_OK;
}
void tcp_abort(struct tcp_pcb *p) { assert(!p->arg); p->aborted = 1; }
void tcp_recved(struct tcp_pcb *p, u16_t n) { p->recved += n; }
u8_t pbuf_free(struct pbuf *p) { assert(p); ++frees; return 1; }
static void connect_peer(struct tcp_pcb *p)
{
    memset(p, 0, sizeof *p); p->space = 8192;
    assert(listening.accept(NULL, p, ERR_OK) == ERR_OK);
}
static void input(struct tcp_pcb *p, const void *data, size_t len, size_t first)
{
    struct pbuf b = {NULL, (void *)((const char *)data + first), (u16_t)(len - first), (u16_t)(len - first)};
    struct pbuf a = {first < len ? &b : NULL, (void *)data, (u16_t)first, (u16_t)len};
    unsigned before = frees;
    assert(p->recv(p->arg, p, &a, ERR_OK) == ERR_OK);
    assert(frees == before + 1);
}
static void ack(struct tcp_pcb *p)
{
    size_t n = p->used - p->acked; p->acked = p->used;
    assert(n && n <= 65535 && p->sent);
    assert(p->sent(p->arg, p, (u16_t)n) == ERR_OK);
}
static void drain(struct tcp_pcb *p)
{
    for (unsigned i = 0; i < 100 && !p->closed && !p->aborted; ++i) {
        if (p->used > p->acked) ack(p);
        else if (p->poll) assert(p->poll(p->arg, p) == ERR_OK);
        http_server_step(clock_ms, 1);
    }
    assert(p->closed && !p->aborted);
    const char *end = strstr((char *)p->wire, "\r\n\r\n");
    const char *length = strstr((char *)p->wire, "Content-Length: ");
    assert(end && length && strstr((char *)p->wire, "Connection: close\r\n"));
    assert(strtoul(length + 16, NULL, 10) == p->used - (size_t)(end + 4 - (char *)p->wire));
}
static size_t binary_request(unsigned char *out, const char *model, const uint8_t *body, size_t n)
{
    int h = sprintf((char *)out, "POST /api/infer/%s HTTP/1.1\r\nHost: board\r\nContent-Type: application/octet-stream\r\nContent-Length: %lu\r\n\r\n", model, (unsigned long)n);
    memcpy(out + h, body, n); return (size_t)h + n;
}
static void parser_tests(void)
{
    http_request_t r;
    uint8_t body[784], request[1200];
    for (unsigned i = 0; i < sizeof body; ++i) body[i] = (uint8_t)i;
    size_t n = binary_request(request, "tensor-diagnostic", body, sizeof body);
    for (size_t split = 0; split <= n; ++split) {
        http_request_init(&r); http_request_feed(&r, request, split);
        assert(http_request_feed(&r, request + split, n - split) == HTTP_COMPLETE);
        assert(r.body_size == sizeof body && !memcmp(r.body, body, sizeof body));
    }
    for (unsigned seed = 1; seed <= 128; ++seed) {
        uint32_t rng = seed; size_t offset = 0;
        http_request_init(&r);
        while (offset < n) {
            rng = rng * 1664525u + 1013904223u;
            size_t chunk = rng % 67 + 1; if (chunk > n - offset) chunk = n - offset;
            http_request_feed(&r, request + offset, chunk); offset += chunk;
        }
        assert(r.result == HTTP_COMPLETE && !memcmp(r.body, body, sizeof body));
    }
    http_request_init(&r);
    for (size_t i = 0; i < n; ++i) http_request_feed(&r, request + i, 1);
    assert(r.result == HTTP_COMPLETE);
    struct { const char *headers; http_parse_result_t expected; } bad[] = {
        { "Content-Length: -1\r\n", HTTP_BAD }, { "Content-Length: +1\r\n", HTTP_BAD },
        { "Content-Length: 1x\r\n", HTTP_BAD }, { "Content-Length: \r\n", HTTP_BAD },
        { "Content-Length: 1\r\nContent-Length: 1\r\n", HTTP_BAD },
        { "Content-Length: 1844674407370955161600\r\n", HTTP_BAD },
        { "Content-Length: 4097\r\n", HTTP_TOO_LARGE }, { "", HTTP_LENGTH_REQUIRED },
        { "Transfer-Encoding: chunked\r\n", HTTP_NOT_IMPLEMENTED },
        { "Expect: 100-continue\r\nContent-Length: 1\r\n", HTTP_EXPECTATION_FAILED },
        { " Content-Length: 1\r\n", HTTP_BAD }, { "Host: other\r\nContent-Length: 0\r\n", HTTP_BAD }
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; ++i) {
        char text[512]; snprintf(text, sizeof text, "POST / HTTP/1.1\r\nHost: b\r\n%s\r\n", bad[i].headers);
        http_request_init(&r); assert(http_request_feed(&r, text, strlen(text)) == bad[i].expected);
    }
    http_request_init(&r);
    char oversized[HTTP_HEADER_MAX + 2]; memset(oversized, 'x', sizeof oversized);
    assert(http_request_feed(&r, oversized, sizeof oversized) == HTTP_HEADERS_TOO_LARGE);
    const char *pipeline = "GET / HTTP/1.1\r\nHost: b\r\n\r\nx";
    http_request_init(&r); assert(http_request_feed(&r, pipeline, strlen(pipeline)) == HTTP_BAD);
    const char *nohost = "GET / HTTP/1.1\r\n\r\n";
    http_request_init(&r); assert(http_request_feed(&r, nohost, strlen(nohost)) == HTTP_BAD);
}
static void inference_tests(void)
{
    uint8_t input_bytes[784]; memset(input_bytes, 0, sizeof input_bytes);
    const ai_model_t *m = ai_model_find("tensor-diagnostic");
    ai_job_t *j, *other;
    ai_input_t in = {input_bytes, 784};
    assert(ai_model_count() == 2 && !ai_model_find("missing") && !ai_model_at(2));
    assert(ai_tensor_validate(&m->input, 783) == AI_INVALID_INPUT);
    ai_tensor_desc_t d = m->input; d.shape[0] = UINT32_MAX;
    assert(ai_tensor_validate(&d, 784) == AI_INVALID_INPUT);
    d = m->input; d.rank = 5; assert(ai_tensor_validate(&d, 784) == AI_INVALID_INPUT);
    d = m->input; d.dtype = (ai_dtype_t)99; assert(ai_tensor_validate(&d, 784) == AI_INVALID_INPUT);
    assert(ai_submit(ai_model_find("mnist"), in, "auto", 0, &j) == AI_UNSUPPORTED && !j);
    assert(ai_submit(m, in, "fpga", 0, &j) == AI_UNSUPPORTED);
    assert(ai_submit(m, in, "missing", 0, &j) == AI_UNSUPPORTED);
    assert(ai_submit(m, (ai_input_t){input_bytes, 783}, "auto", 0, &j) == AI_INVALID_INPUT);
    assert(ai_submit(m, in, "cpu", 0, &j) == AI_OK && j->state == AI_JOB_RUNNING);
    ai_step(1); assert(j->state == AI_JOB_RUNNING);
    assert(ai_submit(m, in, NULL, 0, &other) == AI_OK);
    ai_job_t *third;
    assert(ai_submit(m, in, NULL, 0, &third) == AI_BUSY && !third);
    ai_release(other);
    for (unsigned i = 0; i < 12; ++i) ai_step(2);
    assert(j->state == AI_JOB_DONE && j->status == AI_OK && j->storage.words[1] == 0);
    assert(j->storage.words[0] == 0xfbc49a13u); /* zlib CRC32 of 784 zero bytes */
    ai_release(j);
    assert(ai_submit(m, in, NULL, UINT32_MAX - 100, &j) == AI_OK);
    ai_step(4900); assert(j->status == AI_TIMEOUT && j->state == AI_JOB_DONE); ai_release(j);
    assert(ai_submit(m, in, NULL, 0, &j) == AI_OK); ai_release(j);
    ai_model_t mismatch = *m;
    mismatch.output.shape[0] = 1; mismatch.output.byte_size = 4;
    assert(ai_submit(&mismatch, in, NULL, 0, &j) == AI_OK);
    for (unsigned i = 0; i < 13; ++i) ai_step(1);
    assert(j->state == AI_JOB_DONE && j->status == AI_ERROR);
    api_response_t failure; api_job_response(j, &failure);
    assert(failure.status == 500 && strstr(failure.buffer, "error")); ai_release(j);
}
static void api_tests(void)
{
    const char *paths[] = { "/api/health", "/api/models", "/api/models/mnist", "/api/models/tensor-diagnostic", "/missing", "/api/models/no", "/api/infer/mnist" };
    http_request_t r; api_response_t res;
    for (size_t i = 0; i < sizeof paths / sizeof paths[0]; ++i) {
        http_request_init(&r); strcpy(r.method, "GET"); strcpy(r.path, paths[i]);
        assert(!api_route(&r, &res, (api_context_t){123, 1}));
        assert(res.size < sizeof res.buffer); printf("%.*s\n", (int)res.size, (const char *)res.body);
    }
    strcpy(r.method, "POST"); strcpy(r.path, "/api/infer/mnist"); r.body_size = 784;
    assert(!api_route(&r, &res, (api_context_t){0, 1}) && res.status == 415);
    strcpy(r.content_type, "application/octet-stream");
    assert(!api_route(&r, &res, (api_context_t){0, 1}) && res.status == 503);
    r.body_size = 783; assert(!api_route(&r, &res, (api_context_t){0, 1}) && res.status == 422);
    strcpy(r.path, "/api/infer/tensor-diagnostic?backend=cpu"); r.body_size = 784;
    ai_job_t *j = api_route(&r, &res, (api_context_t){0, 1}); assert(j);
    for (unsigned i = 0; i < 13; ++i) ai_step(1);
    api_job_response(j, &res); assert(res.status == 200);
    printf("%.*s\n", (int)res.size, (const char *)res.body); ai_release(j);
    /* Presentation must trust the backend class, rather than silently running
     * a second argmax on the CPU. Deliberately disagree with the raw maximum. */
    ai_job_t classified = {0};
    classified.model = ai_model_find("mnist");
    classified.backend = ai_backend_at(0);
    classified.status = AI_OK;
    classified.output.size = 10;
    classified.storage.bytes[4] = 127;
    classified.predicted_class = 7;
    classified.has_classification = 1;
    api_job_response(&classified, &res);
    assert(res.status == 200 && strstr(res.buffer, "\"predicted_class\":7"));
    classified.has_classification = 0;
    api_job_response(&classified, &res);
    assert(res.status == 500 && strstr(res.buffer, "missing_classification"));
}
static void transport_tests(void)
{
    static struct tcp_pcb peers[5];
    const char *get = "GET /api/health HTTP/1.1\r\nHost: board\r\n\r\n";
    assert(http_server_start(80) == ERR_OK && http_server_start(80) == ERR_USE);
    for (unsigned repeat = 0; repeat < 100; ++repeat) {
        struct tcp_pcb *p = &peers[0]; connect_peer(p);
        for (size_t i = 0; i < strlen(get); ++i) input(p, get + i, 1, 1);
        p->write_fail = 1; p->close_fail = 1; p->output_fail = 1;
        http_server_step(clock_ms, 1); assert(p->used == 0);
        assert(p->poll(p->arg, p) == ERR_OK); assert(p->used > 0);
        assert(p->recv(p->arg, p, NULL, ERR_OK) == ERR_OK);
        drain(p); assert(p->recved == strlen(get)); assert(strstr((char *)p->wire, "200 OK"));
    }
    for (unsigned i = 0; i < 4; ++i) connect_peer(&peers[i]);
    memset(&peers[4], 0, sizeof peers[4]);
    assert(listening.accept(NULL, &peers[4], ERR_OK) == ERR_ABRT && peers[4].aborted);
    for (unsigned i = 0; i < 4; ++i) { peers[i].error(peers[i].arg, ERR_RST); }
    connect_peer(&peers[0]);
    input(&peers[0], get, strlen(get), 7); peers[0].space = 0;
    http_server_step(clock_ms, 1); assert(!peers[0].used);
    peers[0].space = 256; drain(&peers[0]);
    connect_peer(&peers[0]); input(&peers[0], "POST / HTTP/1.1\r\n", 17, 3);
    clock_ms += HTTP_RECEIVE_IDLE_MS; http_server_step(clock_ms, 1); drain(&peers[0]);
    assert(strstr((char *)peers[0].wire, "408 Request Timeout"));
    connect_peer(&peers[0]); input(&peers[0], "GET /", 5, 2);
    peers[0].recv(peers[0].arg, &peers[0], NULL, ERR_OK); http_server_step(clock_ms, 1); drain(&peers[0]);
    assert(strstr((char *)peers[0].wire, "400 Bad Request"));
    uint8_t binary[1200], body[784]; for (unsigned i = 0; i < 784; ++i) body[i] = (uint8_t)i;
    size_t n = binary_request(binary, "tensor-diagnostic", body, 784);
    connect_peer(&peers[0]); input(&peers[0], binary, n, 200);
    http_server_step(clock_ms, 1);
    connect_peer(&peers[1]); input(&peers[1], get, strlen(get), 4);
    http_server_step(clock_ms, 1); assert(peers[1].used && !peers[0].used); drain(&peers[1]);
    for (unsigned i = 0; i < 13; ++i) http_server_step(++clock_ms, 1);
    drain(&peers[0]); assert(peers[0].recved == n);
    assert(strstr((char *)peers[0].wire, "diagnostic_only"));
    printf("%s\n", strstr((char *)peers[0].wire, "\r\n\r\n") + 4);
    /* Disconnect during a job releases its borrowed input and scheduler slot. */
    connect_peer(&peers[0]); input(&peers[0], binary, n, 201); http_server_step(clock_ms, 1);
    peers[0].error(peers[0].arg, ERR_RST);
    /* An unacknowledged response is aborted on deadline, even with ERR_MEM. */
    connect_peer(&peers[0]); input(&peers[0], get, strlen(get), 3); http_server_step(clock_ms, 1);
    clock_ms += HTTP_TRANSMIT_IDLE_MS; http_server_step(clock_ms, 1); assert(peers[0].aborted);
    clock_ms = UINT32_MAX - 100; connect_peer(&peers[0]);
    clock_ms = 4900; http_server_step(clock_ms, 1); drain(&peers[0]);
    assert(strstr((char *)peers[0].wire, "408 Request Timeout"));
    /* A large static resource spans multiple send windows. */
    connect_peer(&peers[0]); const char *page = "GET / HTTP/1.1\r\nHost: b\r\n\r\n";
    input(&peers[0], page, strlen(page), 10); http_server_step(clock_ms, 1); drain(&peers[0]);
    assert(strstr((char *)peers[0].wire, "<!doctype html>"));
    connect_peer(&peers[0]); const char *wrong_method = "GET /api/infer/mnist HTTP/1.1\r\nHost: b\r\n\r\n";
    input(&peers[0], wrong_method, strlen(wrong_method), 4);
    http_server_step(clock_ms, 1); drain(&peers[0]);
    assert(strstr((char *)peers[0].wire, "405 Method Not Allowed") && strstr((char *)peers[0].wire, "Allow: POST\r\n"));
    connect_peer(&peers[0]); wrong_method = "POST /api/health HTTP/1.1\r\nHost: b\r\nContent-Length: 0\r\n\r\n";
    input(&peers[0], wrong_method, strlen(wrong_method), 4);
    http_server_step(clock_ms, 1); drain(&peers[0]);
    assert(strstr((char *)peers[0].wire, "405 Method Not Allowed") && strstr((char *)peers[0].wire, "Allow: GET\r\n"));
}
int main(void)
{
    ai_init(); parser_tests(); inference_tests(); api_tests(); transport_tests();
    fprintf(stderr, "parser/runtime/API/RAW transport tests passed\n"); return 0;
}
