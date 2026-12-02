/* Purpose: Minimal fake TCP API for callback/error injection tests; real protocol behavior is checked separately. */
#ifndef TEST_LWIP_TCP_H
#define TEST_LWIP_TCP_H
#include <stddef.h>
#include <stdint.h>
#include "err.h"
typedef uint16_t u16_t;
typedef uint8_t u8_t;
struct pbuf { struct pbuf *next; void *payload; u16_t len, tot_len; };
struct tcp_pcb {
    void *arg;
    err_t (*recv)(void *, struct tcp_pcb *, struct pbuf *, err_t);
    err_t (*sent)(void *, struct tcp_pcb *, u16_t);
    err_t (*poll)(void *, struct tcp_pcb *);
    void (*error)(void *, err_t);
    err_t (*accept)(void *, struct tcp_pcb *, err_t);
    size_t used, recved, acked;
    int closed, aborted, write_fail, close_fail, output_fail;
    u16_t space;
    unsigned char wire[65536];
};
#define IPADDR_TYPE_V4 0
#define IP_ANY_TYPE NULL
#define TCP_WRITE_FLAG_COPY 1
struct tcp_pcb *tcp_new_ip_type(int);
err_t tcp_bind(struct tcp_pcb *, const void *, u16_t);
struct tcp_pcb *tcp_listen_with_backlog_and_err(struct tcp_pcb *, u8_t, err_t *);
void tcp_accept(struct tcp_pcb *, err_t (*)(void *, struct tcp_pcb *, err_t));
void tcp_arg(struct tcp_pcb *, void *);
void tcp_recv(struct tcp_pcb *, err_t (*)(void *, struct tcp_pcb *, struct pbuf *, err_t));
void tcp_sent(struct tcp_pcb *, err_t (*)(void *, struct tcp_pcb *, u16_t));
void tcp_err(struct tcp_pcb *, void (*)(void *, err_t));
void tcp_poll(struct tcp_pcb *, err_t (*)(void *, struct tcp_pcb *), u8_t);
u16_t tcp_sndbuf(struct tcp_pcb *);
err_t tcp_write(struct tcp_pcb *, const void *, u16_t, u8_t);
err_t tcp_output(struct tcp_pcb *);
err_t tcp_close(struct tcp_pcb *);
void tcp_abort(struct tcp_pcb *);
void tcp_recved(struct tcp_pcb *, u16_t);
u8_t pbuf_free(struct pbuf *);
#endif
