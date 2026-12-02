/* Module: HTTP parse states, fixed buffer limits and request representation shared by parser and transport. */
#ifndef HTTP_PARSER_H
#define HTTP_PARSER_H
#include <stddef.h>
#include <stdint.h>
#define HTTP_HEADER_MAX 2048u
#define HTTP_BODY_MAX 4096u

typedef enum {
    HTTP_MORE,
    HTTP_COMPLETE,
    HTTP_BAD,
    HTTP_TOO_LARGE,
    HTTP_HEADERS_TOO_LARGE,
    HTTP_LENGTH_REQUIRED,
    HTTP_NOT_IMPLEMENTED,
    HTTP_EXPECTATION_FAILED,
    HTTP_METHOD_NOT_ALLOWED
} http_parse_result_t;

typedef struct {
    char headers[HTTP_HEADER_MAX + 1];
    uint8_t body[HTTP_BODY_MAX];
    size_t header_size, body_size, content_length;
    char method[8], path[128], content_type[64];
    unsigned headers_done;
    http_parse_result_t result;
} http_request_t;

void http_request_init(http_request_t *r);
http_parse_result_t http_request_feed(http_request_t *r, const void *data, size_t n);
unsigned http_parse_status(http_parse_result_t result);
#endif
