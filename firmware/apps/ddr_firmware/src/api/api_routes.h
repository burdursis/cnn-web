/* Module: Route context and response ownership. Static assets may be borrowed; dynamic JSON uses the response-owned buffer. */
#ifndef API_ROUTES_H
#define API_ROUTES_H
#include "network/http_parser.h"
#include "inference/inference.h"
#define API_RESPONSE_MAX 4096u

typedef struct {
    unsigned status;
    const char *content_type;
    const void *body;
    size_t size;
    char buffer[API_RESPONSE_MAX];
} api_response_t;

typedef struct {
    uint32_t uptime_ms;
    unsigned network_ready;
} api_context_t;

void api_error(api_response_t *res, unsigned status, const char *code);
/* Returns a borrowed job when asynchronous. Otherwise res is ready. */
ai_job_t *api_route(const http_request_t *req, api_response_t *res, api_context_t ctx);
void api_job_response(const ai_job_t *job, api_response_t *res);
#endif
