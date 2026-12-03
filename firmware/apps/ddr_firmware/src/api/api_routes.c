/* Module: Transport-to-runtime boundary: validate requests, submit model jobs and serialize bounded
 * JSON responses. */
#include "api_routes.h"
/* Keep model computation separate from HTTP: route to tensor validation and ai_submit, then
 * serialize completed jobs to JSON. This layer does not load weights, execute Conv/GEMM, or
 * access hardware registers. */
#include "inference/backend.h"
#include "inference/model_registry.h"
#include "web/web_resources.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

/* All strings interpolated into JSON are trusted registry constants. Never
 * interpolate request paths, headers or arbitrary backend error strings. */
typedef struct {
    api_response_t *res;
    unsigned failed;
} writer_t;

/* Append formatted JSON only while response capacity remains; latch any failure. */
static void append(writer_t *w, const char *fmt, ...)
{
    int n;
    size_t available;
    va_list ap;
    if (w->failed)
        return;
    available = sizeof w->res->buffer - w->res->size;
    va_start(ap, fmt);
    n = vsnprintf(w->res->buffer + w->res->size, available, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= available) {
        w->failed = 1;
        return;
    }
    w->res->size += (size_t)n;
}

/* Initialize an owned JSON response buffer and status. */
static writer_t begin(api_response_t *r, unsigned status)
{
    r->status = status;
    r->content_type = "application/json";
    r->body = r->buffer;
    r->size = 0;
    return (writer_t){r, 0};
}

/* Return a stable machine-readable error code. */
void api_error(api_response_t *r, unsigned status, const char *code)
{
    writer_t w = begin(r, status);
    append(&w, "{\"error\":\"%s\"}", code);
}

/* Replace an over-capacity JSON response with a bounded error. */
static void finish(writer_t *w)
{
    if (w->failed)
        api_error(w->res, 500, "response_capacity");
}

/* Serialize transport shape, dtype, size and per-tensor quantization metadata. */
static void tensor(writer_t *w, const ai_tensor_desc_t *d)
{
    append(w, "{\"dtype\":\"%s\",\"shape\":[", ai_dtype_name(d->dtype));
    for (uint32_t i = 0; i < d->rank; ++i)
        append(w, "%s%lu", i ? "," : "", (unsigned long)d->shape[i]);
    append(w, "],\"byte_size\":%lu,\"scale\":%.9g,\"zero_point\":%ld}", (unsigned long)d->byte_size,
           (double)d->scale, (long)d->zero_point);
}

/* Describe a model and the actual compiled/probed backend availability. */
static void model(writer_t *w, const ai_model_t *m)
{
    const ai_backend_t *selected = ai_select_backend(m, NULL);
    append(w,
           "{\"id\":\"%s\",\"name\":\"%s\",\"available\":%s,\"diagnostic_only\":%s,"
           "\"backend\":\"%s\",\"input_formats\":[\"application/octet-stream\"],"
           "\"preprocessing\":\"%s\",\"layout\":\"%s\",\"output_semantics\":\"%s\",\"input\":",
           m->id, m->name, selected ? "true" : "false", m->diagnostic ? "true" : "false",
           selected ? selected->name : "unavailable", m->preprocessing, m->input_layout,
           m->output_semantics);
    tensor(w, &m->input);
    append(w, ",\"output\":");
    tensor(w, &m->output);
    append(w, ",\"backends\":[");
    for (size_t i = 0; i < ai_backend_count(); ++i) {
        const ai_backend_t *b = ai_backend_at(i);
        append(w,
               "%s{\"name\":\"%s\",\"available\":%s,\"supports_model\":%s,"
               "\"cooperative\":%s,\"max_rank\":%u,\"dtype_mask\":%lu,\"max_input_bytes\":%lu,"
               "\"max_output_bytes\":%lu}",
               i ? "," : "", b->name, b->available ? "true" : "false",
               ai_select_backend(m, b->name) ? "true" : "false", b->asynchronous ? "true" : "false",
               b->max_rank, (unsigned long)b->dtype_mask, (unsigned long)b->max_input_bytes,
               (unsigned long)b->max_output_bytes);
    }
    append(w, "]}");
}

/* Map runtime outcomes to defined HTTP statuses. */
static unsigned status_code(ai_status_t status)
{
    switch (status) {
    case AI_BUSY:
        return 503;
    case AI_INVALID_INPUT:
        return 422;
    case AI_UNSUPPORTED:
        return 503;
    case AI_TIMEOUT:
        return 504;
    default:
        return 500;
    }
}

/* Dispatch static assets/metadata or validate and submit one binary tensor. */
ai_job_t *api_route(const http_request_t *req, api_response_t *res, api_context_t ctx)
{
    writer_t w;
    const ai_model_t *m;
    const char *path = req->path;
    if (!strcmp(req->method, "GET")) {
        const web_resource_t *resource = web_resource_find(path);
        if (resource) {
            res->status = 200;
            res->content_type = resource->type;
            res->body = resource->data;
            res->size = resource->size;
        } else if (!strcmp(path, "/api/health")) {
            w = begin(res, 200);
            append(&w,
                   "{\"status\":\"ok\",\"firmware\":\"embedded-ai/1\",\"uptime_ms\":%lu,"
                   "\"network_ready\":%s,\"latency_resolution_us\":1000}",
                   (unsigned long)ctx.uptime_ms, ctx.network_ready ? "true" : "false");
            finish(&w);
        } else if (!strcmp(path, "/api/models")) {
            w = begin(res, 200);
            append(&w, "{\"models\":[");
            for (size_t i = 0; i < ai_model_count(); ++i) {
                if (i)
                    append(&w, ",");
                model(&w, ai_model_at(i));
            }
            append(&w, "]}");
            finish(&w);
        } else if (!strncmp(path, "/api/models/", 12)) {
            m = ai_model_find(path + 12);
            if (!m)
                api_error(res, 404, "model_not_found");
            else {
                w = begin(res, 200);
                model(&w, m);
                finish(&w);
            }
        } else if (!strncmp(path, "/api/infer/", 11))
            api_error(res, 405, "use_post");
        else
            api_error(res, 404, "not_found");
    } else if (!strncmp(path, "/api/infer/", 11)) {
        char id[64];
        const char *backend = "auto", *query = strchr(path + 11, '?');
        size_t len = query ? (size_t)(query - path - 11) : strlen(path + 11);
        ai_job_t *j = NULL;
        ai_status_t status;
        if (!len || len >= sizeof id) {
            api_error(res, 404, "model_not_found");
            return NULL;
        }
        memcpy(id, path + 11, len);
        id[len] = 0;
        m = ai_model_find(id);
        if (!m) {
            api_error(res, 404, "model_not_found");
            return NULL;
        }
        if (query) {
            if (strncmp(query, "?backend=", 9) || !query[9] || strchr(query + 9, '&')) {
                api_error(res, 400, "invalid_backend_query");
                return NULL;
            }
            backend = query + 9;
        }
        if (strcmp(req->content_type, "application/octet-stream")) {
            api_error(res, 415, "use_application_octet_stream");
            return NULL;
        }
        status = ai_submit(m, (ai_input_t){req->body, (uint32_t)req->body_size}, backend,
                           ctx.uptime_ms, &j);
        if (status != AI_OK)
            api_error(res, status_code(status), ai_status_name(status));
        return j;
    } else {
        if (web_resource_find(path) || !strcmp(path, "/api/health") ||
            !strcmp(path, "/api/models") || !strncmp(path, "/api/models/", 12))
            api_error(res, 405, "use_get");
        else
            api_error(res, 404, "not_found");
    }
    return NULL;
}

/* Dequantize signed/unsigned classification outputs for display only. */
static float class_score(const ai_job_t *j, unsigned i)
{
    /* Dequantize output logits for presentation only. This does not modify weights or FPGA
     * results. */
    const ai_tensor_desc_t *d = &j->model->output;
    if (d->dtype == AI_DTYPE_FP32)
        return j->storage.floats[i];
    float value =
        d->dtype == AI_DTYPE_INT8 ? (float)(int8_t)j->storage.bytes[i] : (float)j->storage.bytes[i];
    return (value - (float)d->zero_point) * d->scale;
}

/* Serialize a completed result, signed argmax and measured execution counters. */
void api_job_response(const ai_job_t *j, api_response_t *res)
{
    writer_t w;
    if (j->status != AI_OK) {
        api_error(res, status_code(j->status), ai_status_name(j->status));
        return;
    }
    w = begin(res, 200);
    append(&w,
           "{\"model\":\"%s\",\"status\":\"%s\",\"backend\":\"%s\",\"latency_us\":%lu,"
           "\"latency_resolution_us\":1000,\"output\":",
           j->model->id, j->model->diagnostic ? "diagnostic_only" : "ok", j->backend->name,
           (unsigned long)j->latency_us);
    tensor(&w, &j->model->output);
    append(&w, ",\"values\":[");
    for (uint32_t i = 0, n = 0; i < j->output.size; ++n) {
        if (n)
            append(&w, ",");
        switch (j->model->output.dtype) {
        case AI_DTYPE_UINT8:
            append(&w, "%u", j->storage.bytes[i++]);
            break;
        case AI_DTYPE_INT8:
            append(&w, "%d", (int)(int8_t)j->storage.bytes[i++]);
            break;
        case AI_DTYPE_INT16: {
            int16_t v;
            memcpy(&v, j->storage.bytes + i, 2);
            i += 2;
            append(&w, "%d", v);
            break;
        }
        case AI_DTYPE_INT32:
            append(&w, "%ld", (long)(int32_t)j->storage.words[n]);
            i += 4;
            break;
        case AI_DTYPE_UINT32:
            append(&w, "%lu", (unsigned long)j->storage.words[n]);
            i += 4;
            break;
        case AI_DTYPE_FP32:
            if (!isfinite(j->storage.floats[n])) {
                api_error(res, 500, "nonfinite_output");
                return;
            }
            append(&w, "%.9g", (double)j->storage.floats[n]);
            i += 4;
            break;
        default:
            api_error(res, 500, "unsupported_output");
            return;
        }
    }
    append(&w, "]");
    if (!strcmp(j->model->output_semantics, "classification") &&
        (j->model->output.dtype == AI_DTYPE_FP32 || j->model->output.dtype == AI_DTYPE_INT8 ||
         j->model->output.dtype == AI_DTYPE_UINT8)) {
        unsigned count = j->output.size / (j->model->output.dtype == AI_DTYPE_FP32 ? 4u : 1u);
        /* Argmax belongs to inference, not HTTP presentation. */
        if (!j->has_classification || j->predicted_class >= count) {
            api_error(res, 500, "missing_classification");
            return;
        }
        unsigned best = j->predicted_class;
        append(&w, ",\"predicted_class\":%u,\"scores\":[", best);
        for (unsigned i = 0; i < count; ++i)
            append(&w, "%s%.9g", i ? "," : "", (double)class_score(j, i));
        append(&w, "],\"score_semantics\":\"logits\"");
    }
    if (j->execution)
        append(&w,
               ",\"execution\":\"%s\",\"accelerator_cycles\":%lu,\"accelerated_macs\":%lu,"
               "\"accelerator_clock_hz\":%lu,\"mac_cycles\":%lu,\"operator_cycles\":%lu,"
               "\"model_load_cycles\":%lu,\"model_cache_hit\":%s,\"model_upload_words\":%lu,"
               "\"bias_upload_words\":%lu",
               j->execution, (unsigned long)j->accelerator_cycles,
               (unsigned long)j->accelerated_macs, (unsigned long)j->accelerator_clock_hz,
               (unsigned long)j->mac_cycles, (unsigned long)j->operator_cycles,
               (unsigned long)j->model_load_cycles, j->model_cache_hit ? "true" : "false",
               (unsigned long)j->model_upload_words, (unsigned long)j->bias_upload_words);
    append(&w, "}");
    finish(&w);
}
