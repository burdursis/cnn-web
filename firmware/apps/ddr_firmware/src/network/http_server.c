/* Module: Fixed-pool lwIP RAW TCP server. Callbacks only transfer data; the main loop dispatches
 * routes, advances jobs and closes connections. */
#include "http_server.h"
#include "http_parser.h"
#include "api/api_routes.h"
#include "lwip/tcp.h"
#include "lwip/sys.h"
#include <string.h>
#include <stdio.h>

typedef enum { CONN_FREE, CONN_RECEIVE, CONN_READY, CONN_JOB, CONN_SEND } state_t;

typedef struct {
    state_t state;
    struct tcp_pcb *pcb;
    uint32_t accepted_ms, progress_ms;
    http_request_t request;
    api_response_t response;
    ai_job_t *job;
    char header[384];
    size_t header_size, queued, acknowledged;
} connection_t;

static connection_t connections[HTTP_MAX_CONNECTIONS];
static struct tcp_pcb *listener;
static err_t receive(void *, struct tcp_pcb *, struct pbuf *, err_t);
static err_t sent(void *, struct tcp_pcb *, u16_t);
static err_t poll(void *, struct tcp_pcb *);
static void failed(void *, err_t);

/* Bind callbacks to the connection slot that owns this PCB. */
static void callbacks(connection_t *c)
{
    tcp_arg(c->pcb, c);
    tcp_recv(c->pcb, receive);
    tcp_sent(c->pcb, sent);
    tcp_err(c->pcb, failed);
    tcp_poll(c->pcb, poll, 2);
}

/* Clear callbacks before PCB destruction or ownership transfer. */
static void detach(struct tcp_pcb *pcb)
{
    tcp_arg(pcb, NULL);
    tcp_recv(pcb, NULL);
    tcp_sent(pcb, NULL);
    tcp_err(pcb, NULL);
    tcp_poll(pcb, NULL, 0);
}

/* Release a borrowed inference job exactly once and return the static slot to FREE. */
static void release(connection_t *c)
{
    ai_release(c->job);
    c->job = NULL;
    c->pcb = NULL;
    c->state = CONN_FREE;
}

/* Detach, release application state, then abort the PCB; callbacks must return ERR_ABRT. */
static err_t abort_connection(connection_t *c)
{
    struct tcp_pcb *pcb = c->pcb;
    detach(pcb);
    release(c);
    tcp_abort(pcb);
    return ERR_ABRT;
}

/* Handle a fatal TCP error after lwIP has already destroyed the PCB. */
static void failed(void *arg, err_t err)
{
    (void)err;
    if (arg)
        release(arg); /* lwIP has already freed the PCB. */
}

/* Map supported response codes to fixed HTTP reason phrases. */
static const char *reason(unsigned s)
{
    switch (s) {
    case 200:
        return "OK";
    case 400:
        return "Bad Request";
    case 404:
        return "Not Found";
    case 405:
        return "Method Not Allowed";
    case 408:
        return "Request Timeout";
    case 411:
        return "Length Required";
    case 413:
        return "Content Too Large";
    case 415:
        return "Unsupported Media Type";
    case 417:
        return "Expectation Failed";
    case 422:
        return "Unprocessable Content";
    case 431:
        return "Request Header Fields Too Large";
    case 501:
        return "Not Implemented";
    case 503:
        return "Service Unavailable";
    case 504:
        return "Gateway Timeout";
    default:
        return "Internal Server Error";
    }
}

/* Construct bounded response headers and transition the connection to SEND. */
static void response_ready(connection_t *c, uint32_t now)
{
    const char *allow = "";
    if (c->response.status == 405) {
        if (!strncmp(c->request.path, "/api/infer/", 11))
            allow = "Allow: POST\r\n";
        else if (c->request.method[0])
            allow = "Allow: GET\r\n";
        else
            allow = "Allow: GET, POST\r\n";
    }
    int n = snprintf(
        c->header, sizeof c->header,
        "HTTP/1.1 %u %s\r\nContent-Type: %s\r\nContent-Length: %lu\r\n"
        "Connection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n%s\r\n",
        c->response.status, reason(c->response.status), c->response.content_type,
        (unsigned long)c->response.size, allow);
    if (n < 0 || (size_t)n >= sizeof c->header) {
        abort_connection(c);
        return;
    }
    c->header_size = (size_t)n;
    c->queued = c->acknowledged = 0;
    c->progress_ms = now;
    c->state = CONN_SEND;
}

/* At most four writes per invocation. Never spin on memory pressure. Data is
 * copied into lwIP so a successful close may safely release the slot. */
/* Queue bounded copied output while preserving progress across send-buffer pressure. */
static err_t transmit(connection_t *c)
{
    size_t total = c->header_size + c->response.size;
    for (unsigned writes = 0; writes < 4 && c->queued < total; ++writes) {
        const uint8_t *data;
        size_t remaining, n;
        err_t err;
        if (c->queued < c->header_size) {
            data = (const uint8_t *)c->header + c->queued;
            remaining = c->header_size - c->queued;
        } else {
            size_t offset = c->queued - c->header_size;
            data = (const uint8_t *)c->response.body + offset;
            remaining = c->response.size - offset;
        }
        n = tcp_sndbuf(c->pcb);
        if (n > 1460)
            n = 1460;
        if (n > remaining)
            n = remaining;
        if (!n)
            break;
        err = tcp_write(c->pcb, data, (u16_t)n, TCP_WRITE_FLAG_COPY);
        if (err == ERR_MEM)
            break;
        if (err != ERR_OK)
            return abort_connection(c);
        c->queued += n;
    }
    {
        err_t err = tcp_output(c->pcb);
        if (err != ERR_OK && err != ERR_MEM && err != ERR_BUF && err != ERR_RTE)
            return abort_connection(c);
    }
    return ERR_OK;
}

/* Defer close until tcp_input has finished delivering this segment's receive
 * data and FIN. lwIP calls sent before recv and before restoring the FIN's
 * receive-window byte: closing from sent can spuriously reset a half-close. */
/* Close only after ACK completion and outside the TCP input callback stack. */
static void close_finished(connection_t *c)
{
    if (c->acknowledged == c->header_size + c->response.size) {
        struct tcp_pcb *pcb = c->pcb;
        err_t err;
        detach(pcb);
        err = tcp_close(pcb);
        if (err == ERR_OK)
            release(c);
        else {
            callbacks(c);
            if (err != ERR_MEM)
                abort_connection(c);
        }
    }
}

/* Track acknowledged bytes and resume pending transmission. */
static err_t sent(void *arg, struct tcp_pcb *pcb, u16_t len)
{
    connection_t *c = arg;
    (void)pcb;
    if (!c)
        return ERR_OK;
    c->acknowledged += len;
    c->progress_ms = sys_now();
    return c->state == CONN_SEND ? transmit(c) : ERR_OK;
}

/* Retry pending output when lwIP periodically polls an idle connection. */
static err_t poll(void *arg, struct tcp_pcb *pcb)
{
    connection_t *c = arg;
    (void)pcb;
    return c && c->state == CONN_SEND ? transmit(c) : ERR_OK;
}

/* Copy/credit/free each received pbuf chain once; preserve valid peer half-close. */
static err_t receive(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    connection_t *c = arg;
    if (!c) {
        if (p)
            pbuf_free(p);
        return ERR_OK;
    }
    if (err != ERR_OK) {
        if (p)
            pbuf_free(p);
        return abort_connection(c);
    }
    if (!p) {
        /* A peer may half-close its sending side and still read our response. */
        if (c->state == CONN_RECEIVE) {
            c->request.result = HTTP_BAD;
            c->state = CONN_READY;
        }
        return ERR_OK;
    }
    if (c->state == CONN_RECEIVE || c->state == CONN_READY) {
        for (struct pbuf *q = p; q; q = q->next)
            http_request_feed(&c->request, q->payload, q->len);
        if (c->request.result != HTTP_MORE)
            c->state = CONN_READY;
        c->progress_ms = sys_now();
    }
    /* Every accepted pbuf chain is acknowledged once and freed once, including
     * rejected requests and data sent after the first request. */
    tcp_recved(pcb, p->tot_len);
    pbuf_free(p);
    return ERR_OK;
}

/* Admit a PCB only when a static connection slot is available. */
static err_t accept_connection(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg;
    if (err != ERR_OK || !pcb)
        return err;
    for (unsigned i = 0; i < HTTP_MAX_CONNECTIONS; ++i) {
        connection_t *c = &connections[i];
        if (c->state != CONN_FREE)
            continue;
        memset(c, 0, sizeof *c);
        c->pcb = pcb;
        c->state = CONN_RECEIVE;
        c->accepted_ms = c->progress_ms = sys_now();
        http_request_init(&c->request);
        callbacks(c);
        return ERR_OK;
    }
    tcp_abort(pcb);
    return ERR_ABRT;
}

/* Allocate and bind the listener without creating an OS thread. */
err_t http_server_start(uint16_t port)
{
    struct tcp_pcb *pcb, *listening;
    err_t err;
    if (listener)
        return ERR_USE;
    pcb = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (!pcb)
        return ERR_MEM;
    err = tcp_bind(pcb, IP_ANY_TYPE, port);
    if (err != ERR_OK) {
        tcp_abort(pcb);
        return err;
    }
    listening = tcp_listen_with_backlog_and_err(pcb, HTTP_MAX_CONNECTIONS, &err);
    if (!listening) {
        tcp_abort(pcb);
        return err;
    }
    listener = listening;
    tcp_accept(listener, accept_connection);
    return ERR_OK;
}

/* Advance jobs, enforce connection deadlines and send/close completed responses. */
void http_server_step(uint32_t now, unsigned network_ready)
{
    ai_step(now);
    for (unsigned i = 0; i < HTTP_MAX_CONNECTIONS; ++i) {
        connection_t *c = &connections[i];
        if (c->state == CONN_RECEIVE &&
            ((uint32_t)(now - c->progress_ms) >= HTTP_RECEIVE_IDLE_MS ||
             (uint32_t)(now - c->accepted_ms) >= HTTP_REQUEST_DEADLINE_MS)) {
            api_error(&c->response, 408, "receive_timeout");
            response_ready(c, now);
        }
        if (c->state == CONN_READY) {
            if (c->request.result != HTTP_COMPLETE) {
                api_error(&c->response, http_parse_status(c->request.result),
                          "invalid_http_request");
                response_ready(c, now);
            } else {
                c->job = api_route(&c->request, &c->response, (api_context_t){now, network_ready});
                if (c->job)
                    c->state = CONN_JOB;
                else
                    response_ready(c, now);
            }
        }
        if (c->state == CONN_JOB && c->job->state == AI_JOB_DONE) {
            api_job_response(c->job, &c->response);
            ai_release(c->job);
            c->job = NULL;
            response_ready(c, now);
        }
        if (c->state == CONN_SEND) {
            if ((uint32_t)(now - c->progress_ms) >= HTTP_TRANSMIT_IDLE_MS)
                abort_connection(c);
            else {
                transmit(c);
                if (c->state == CONN_SEND)
                    close_finished(c);
            }
        }
    }
}
