/* Module: Incremental bounded HTTP parser. Headers may be split across packets; tensor bodies are
 * arbitrary binary bytes. */
#include "http_parser.h"
#include <string.h>
#include <ctype.h>

/* Reset parser state before reusing a connection slot. */
void http_request_init(http_request_t *r)
{
    memset(r, 0, sizeof *r);
}

/* Compare HTTP header names case-insensitively without changing stored values. */
static int equal_ci(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a++) != tolower((unsigned char)*b++))
            return 0;
    }
    return *a == *b;
}

/* Accept only valid HTTP token characters in header names. */
static int token(unsigned char c)
{
    return isalnum(c) || (c && strchr("!#$%&'*+-.^_`|~", c));
}

/* Validate method, path and framing once the complete header block is available. */
static http_parse_result_t parse_headers(http_request_t *r)
{
    char *line = r->headers, *end = strstr(line, "\r\n"), *a, *b;
    unsigned host = 0, length = 0, type = 0;
    if (!end)
        return HTTP_BAD;
    *end = 0;
    a = strchr(line, ' ');
    if (!a)
        return HTTP_BAD;
    *a++ = 0;
    b = strchr(a, ' ');
    if (!b)
        return HTTP_BAD;
    *b++ = 0;
    if (strcmp(b, "HTTP/1.1") || a[0] != '/' || strlen(a) >= sizeof r->path)
        return HTTP_BAD;
    for (const char *p = a; *p; ++p)
        if ((unsigned char)*p <= 32 || (unsigned char)*p >= 127 || *p == '#')
            return HTTP_BAD;
    if (strcmp(line, "GET") && strcmp(line, "POST"))
        return HTTP_METHOD_NOT_ALLOWED;
    /* Explicit byte counts also avoid the installed MicroBlaze newlib strcpy
     * aligned tail path, which truncated GET to G on the physical target. */
    memcpy(r->method, line, strlen(line) + 1);
    memcpy(r->path, a, strlen(a) + 1);
    line = end + 2;
    while (*line) {
        end = strstr(line, "\r\n");
        if (!end)
            return HTTP_BAD;
        *end = 0;
        if (!*line)
            break;
        a = strchr(line, ':');
        if (!a || a == line)
            return HTTP_BAD;
        for (char *p = line; p < a; ++p)
            if (!token((unsigned char)*p))
                return HTTP_BAD;
        *a++ = 0;
        while (*a == ' ' || *a == '\t')
            ++a;
        b = end;
        while (b > a && (b[-1] == ' ' || b[-1] == '\t'))
            *--b = 0;
        for (char *p = a; *p; ++p)
            if (((unsigned char)*p < 32 && *p != '\t') || (unsigned char)*p == 127)
                return HTTP_BAD;
        if (equal_ci(line, "host")) {
            if (host++ || !*a)
                return HTTP_BAD;
        } else if (equal_ci(line, "content-length")) {
            size_t n = 0;
            if (length++ || !*a)
                return HTTP_BAD;
            for (; *a; ++a) {
                if (*a < '0' || *a > '9')
                    return HTTP_BAD;
                if (n > (SIZE_MAX - (unsigned)(*a - '0')) / 10)
                    return HTTP_BAD;
                n = n * 10 + (unsigned)(*a - '0');
            }
            r->content_length = n;
        } else if (equal_ci(line, "content-type")) {
            if (type++ || strlen(a) >= sizeof r->content_type)
                return HTTP_BAD;
            for (size_t i = 0; i <= strlen(a); ++i)
                r->content_type[i] = (char)tolower((unsigned char)a[i]);
        } else if (equal_ci(line, "transfer-encoding"))
            return HTTP_NOT_IMPLEMENTED;
        else if (equal_ci(line, "expect"))
            return HTTP_EXPECTATION_FAILED;
        line = end + 2;
    }
    if (!host)
        return HTTP_BAD;
    if (!strcmp(r->method, "POST") && !length)
        return HTTP_LENGTH_REQUIRED;
    if (r->content_length > HTTP_BODY_MAX)
        return HTTP_TOO_LARGE;
    if (!strcmp(r->method, "GET") && r->content_length)
        return HTTP_BAD;
    return r->content_length ? HTTP_MORE : HTTP_COMPLETE;
}

/* Consume any packet fragment, including embedded zero bytes in tensor data. */
http_parse_result_t http_request_feed(http_request_t *r, const void *data, size_t n)
{
    const uint8_t *p = data;
    if (r->result != HTTP_MORE) {
        if (n && r->result == HTTP_COMPLETE)
            r->result = HTTP_BAD;
        return r->result;
    }
    while (n && !r->headers_done) {
        unsigned char c = *p++;
        --n;
        if (!c || c > 127)
            return r->result = HTTP_BAD;
        if (r->header_size == HTTP_HEADER_MAX)
            return r->result = HTTP_HEADERS_TOO_LARGE;
        r->headers[r->header_size++] = (char)c;
        r->headers[r->header_size] = 0;
        if (r->header_size >= 4 && !memcmp(r->headers + r->header_size - 4, "\r\n\r\n", 4)) {
            r->headers_done = 1;
            r->result = parse_headers(r);
            if (r->result != HTTP_MORE && r->result != HTTP_COMPLETE)
                return r->result;
        }
    }
    if (r->headers_done) {
        if (n > r->content_length - r->body_size)
            return r->result = HTTP_BAD;
        if (n)
            memcpy(r->body + r->body_size, p, n);
        r->body_size += n;
        if (r->body_size == r->content_length)
            r->result = HTTP_COMPLETE;
    }
    return r->result;
}

/* Translate a parser outcome to the HTTP status returned by the transport. */
unsigned http_parse_status(http_parse_result_t result)
{
    switch (result) {
    case HTTP_TOO_LARGE:
        return 413;
    case HTTP_HEADERS_TOO_LARGE:
        return 431;
    case HTTP_LENGTH_REQUIRED:
        return 411;
    case HTTP_NOT_IMPLEMENTED:
        return 501;
    case HTTP_EXPECTATION_FAILED:
        return 417;
    case HTTP_METHOD_NOT_ALLOWED:
        return 405;
    default:
        return 400;
    }
}
