/* Module: Model-independent cooperative job scheduler. Owns output storage and enforces
 * deadlines/cancellation before releasing borrowed input. */
#include "inference.h"
#include "backend.h"
#include <string.h>
#include <math.h>
static ai_job_t jobs[AI_MAX_JOBS];
static ai_job_t preparation;
static size_t prepare_index;
/* There are two software job slots. The FPGA backend serializes ownership of one physical
 * engine. This layer manages job lifetime without interpreting model layers. */
static const ai_backend_t *const backends[] = {&ai_cpu_backend, &ai_fpga_backend};

/* Serialize a stable status name without leaking arbitrary backend strings. */
const char *ai_status_name(ai_status_t s)
{
    static const char *const names[] = {"ok",    "busy",      "invalid_input", "unsupported",
                                        "error", "cancelled", "timeout"};
    return (unsigned)s < sizeof names / sizeof names[0] ? names[s] : "error";
}

/* Serialize the supported transport dtype names. */
const char *ai_dtype_name(ai_dtype_t d)
{
    static const char *const names[] = {"uint8", "int8", "int16", "fp32", "int32", "uint32"};
    return (unsigned)d < sizeof names / sizeof names[0] ? names[d] : "unknown";
}

/* Check shape products, byte counts and quantization metadata with overflow protection. */
ai_status_t ai_tensor_validate(const ai_tensor_desc_t *d, uint32_t bytes)
{
    static const uint8_t widths[] = {1, 1, 2, 4, 4, 4};
    uint32_t size;
    if (!d || (unsigned)d->dtype >= sizeof widths || !d->rank || d->rank > AI_MAX_RANK ||
        !isfinite(d->scale) || d->scale <= 0)
        return AI_INVALID_INPUT;
    if ((d->dtype == AI_DTYPE_UINT8 && (d->zero_point < 0 || d->zero_point > 255)) ||
        (d->dtype == AI_DTYPE_INT8 && (d->zero_point < -128 || d->zero_point > 127)) ||
        (d->dtype == AI_DTYPE_INT16 && (d->zero_point < -32768 || d->zero_point > 32767)))
        return AI_INVALID_INPUT;
    size = widths[d->dtype];
    for (uint32_t i = 0; i < d->rank; ++i) {
        if (!d->shape[i] || d->shape[i] > UINT32_MAX / size)
            return AI_INVALID_INPUT;
        size *= d->shape[i];
    }
    for (uint32_t i = d->rank; i < AI_MAX_RANK; ++i)
        if (d->shape[i])
            return AI_INVALID_INPUT;
    return size == bytes && size == d->byte_size ? AI_OK : AI_INVALID_INPUT;
}

/* Return the number of compiled backend descriptors. */
size_t ai_backend_count(void)
{
    return sizeof backends / sizeof backends[0];
}

/* Read a backend descriptor for capability reporting. */
const ai_backend_t *ai_backend_at(size_t i)
{
    return i < ai_backend_count() ? backends[i] : NULL;
}

/* Honor an explicit backend request; never silently substitute unsupported execution. */
const ai_backend_t *ai_select_backend(const ai_model_t *m, const char *name)
{
    if (!m)
        return NULL;
    for (size_t i = 0; i < ai_backend_count(); ++i) {
        const ai_backend_t *b = backends[i];
        if (name && strcmp(name, "auto") && strcmp(name, b->name))
            continue;
        if (b->available && m->input.rank <= b->max_rank && (unsigned)m->input.dtype < 32 &&
            (b->dtype_mask & (1u << m->input.dtype)) && m->input.byte_size <= b->max_input_bytes &&
            m->output.byte_size <= b->max_output_bytes && b->supports(m))
            return b;
    }
    return NULL;
}

/* Reset static software jobs during application startup. */
void ai_init(void)
{
    memset(jobs, 0, sizeof jobs);
    memset(&preparation, 0, sizeof preparation);
    prepare_index = 0;
}

/* Prepare backend-owned immutable state before HTTP can admit inference jobs.
 * Reuse the ordinary cancel contract so timed-out startup never leaves an owner. */
ai_status_t ai_prepare(uint32_t now_ms)
{
    while (prepare_index < ai_backend_count()) {
        const ai_backend_t *b = backends[prepare_index];
        if (!b->available || !b->prepare) {
            ++prepare_index;
            continue;
        }
        if (preparation.state == AI_JOB_DONE)
            return preparation.status;
        if (preparation.state == AI_JOB_FREE) {
            preparation.state = AI_JOB_RUNNING;
            preparation.started_ms = now_ms;
            preparation.backend = b;
        }
        ai_status_t status = (uint32_t)(now_ms - preparation.started_ms) >= 5000
                                 ? AI_TIMEOUT
                                 : b->prepare(&preparation);
        if (status == AI_BUSY)
            return status;
        if (status != AI_OK && status != AI_UNSUPPORTED) {
            b->cancel(&preparation);
            preparation.state = AI_JOB_DONE;
            preparation.status = status;
            return status;
        }
        memset(&preparation, 0, sizeof preparation);
        ++prepare_index;
    }
    return AI_OK;
}

/* Validate completed output size and record elapsed on-board job time. */
static void finish_job(ai_job_t *j, uint32_t now_ms)
{
    if (j->status == AI_OK && (j->output.size > j->output.capacity ||
                               ai_tensor_validate(&j->model->output, j->output.size) != AI_OK))
        j->status = AI_ERROR;
    j->latency_us = (now_ms - j->started_ms) * 1000u;
    j->state = AI_JOB_DONE;
}

/* Validate tensors, check physical-engine admission and borrow input only on success. */
ai_status_t ai_submit(const ai_model_t *m, ai_input_t input, const char *backend, uint32_t now_ms,
                      ai_job_t **out)
{
    const ai_backend_t *b;
    if (!out)
        return AI_INVALID_INPUT;
    *out = NULL;
    if (!m || !input.data || input.size > AI_MAX_INPUT_BYTES ||
        ai_tensor_validate(&m->input, input.size) != AI_OK ||
        ai_tensor_validate(&m->output, m->output.byte_size) != AI_OK ||
        m->output.byte_size > AI_MAX_OUTPUT_BYTES)
        return AI_INVALID_INPUT;
    b = ai_select_backend(m, backend);
    if (!b)
        return AI_UNSUPPORTED;
    if (b->ready && !b->ready())
        return AI_BUSY;
    for (unsigned i = 0; i < AI_MAX_JOBS; ++i)
        if (jobs[i].state == AI_JOB_FREE) {
            ai_job_t *j = &jobs[i];
            memset(j, 0, sizeof *j);
            j->state = AI_JOB_RUNNING;
            j->model = m;
            j->backend = b;
            j->input = input;
            j->started_ms = now_ms;
            j->output.data = j->storage.bytes;
            j->output.capacity = AI_MAX_OUTPUT_BYTES;
            j->status = b->start(j);
            if (j->status != AI_BUSY)
                finish_job(j, now_ms);
            *out = j;
            return AI_OK;
        }
    return AI_BUSY;
}

/* Advance each running backend once and enforce the wrap-safe deadline. */
void ai_step(uint32_t now_ms)
{
    /* Called once per main-loop iteration. Backends must return promptly. At the five-second
     * deadline, cancellation completes before borrowed input storage is released. */
    for (unsigned i = 0; i < AI_MAX_JOBS; ++i) {
        ai_job_t *j = &jobs[i];
        if (j->state != AI_JOB_RUNNING)
            continue;
        if ((uint32_t)(now_ms - j->started_ms) >= 5000) {
            j->backend->cancel(j);
            j->status = AI_TIMEOUT;
        } else
            j->status = j->backend->step(j);
        if (j->status == AI_BUSY)
            continue;
        finish_job(j, now_ms);
    }
}

/* Cancel active hardware before freeing the job and its borrowed input reference. */
void ai_release(ai_job_t *j)
{
    if (!j)
        return;
    if (j->state == AI_JOB_RUNNING)
        j->backend->cancel(j);
    memset(j, 0, sizeof *j);
}
