/* Module: HTTP listener configuration and cooperative server entry points; protocol implementation stays private. */
#ifndef HTTP_SERVER_H
#define HTTP_SERVER_H
#include <stdint.h>
#include "lwip/err.h"
#define HTTP_MAX_CONNECTIONS 4
#define HTTP_RECEIVE_IDLE_MS 5000u
#define HTTP_REQUEST_DEADLINE_MS 15000u
#define HTTP_TRANSMIT_IDLE_MS 15000u
err_t http_server_start(uint16_t port);
/* Call once per main-loop iteration after network input and timer processing. */
void http_server_step(uint32_t now_ms, unsigned network_ready);
#endif
