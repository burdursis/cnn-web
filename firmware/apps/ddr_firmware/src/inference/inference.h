/* Module: Public tensor, model and job contracts. Scale/zero point describe tensors;
 * backend-specific layer arithmetic is separate. */
#ifndef INFERENCE_H
#define INFERENCE_H
#include <stddef.h>
#include <stdint.h>
#define AI_MAX_RANK 4
#define AI_MAX_JOBS 2
#define AI_MAX_INPUT_BYTES 4096u
#define AI_MAX_OUTPUT_BYTES 256u

typedef enum {
    AI_DTYPE_UINT8,
    AI_DTYPE_INT8,
    AI_DTYPE_INT16,
    AI_DTYPE_FP32,
    AI_DTYPE_INT32,
    AI_DTYPE_UINT32
} ai_dtype_t;

typedef struct {
    ai_dtype_t dtype;
    uint32_t rank, shape[AI_MAX_RANK], byte_size;
    float scale;
    int32_t zero_point;
} ai_tensor_desc_t;

typedef struct {
    const void *data;
    uint32_t size;
} ai_input_t;

typedef struct {
    void *data;
    uint32_t capacity, size;
} ai_output_t;

typedef enum {
    AI_OK,
    AI_BUSY,
    AI_INVALID_INPUT,
    AI_UNSUPPORTED,
    AI_ERROR,
    AI_CANCELLED,
    AI_TIMEOUT
} ai_status_t;

typedef enum { AI_JOB_FREE, AI_JOB_RUNNING, AI_JOB_DONE } ai_job_state_t;

typedef struct ai_model {
    const char *id, *name, *preprocessing, *input_layout, *output_semantics;
    ai_tensor_desc_t input, output;
    unsigned diagnostic;
} ai_model_t;
struct ai_backend;

typedef struct ai_job {
    ai_job_state_t state;
    ai_status_t status;
    const ai_model_t *model;
    const struct ai_backend *backend;
    ai_input_t input;
    uint32_t started_ms, latency_us, cursor, crc, sum;
    uint32_t accelerated_macs, accelerator_cycles, accelerator_clock_hz;
    /* Hardware busy cycles exclude PIO/scheduling; their sum is accelerator_cycles. */
    uint32_t mac_cycles, operator_cycles, model_load_cycles;
    uint32_t model_upload_words, bias_upload_words;
    unsigned model_cache_hit;
    /* Classification is supplied by the backend; API serialization never runs argmax. */
    uint32_t predicted_class;
    unsigned has_classification;
    const char *execution;

    /* Naturally aligned output storage; owned by the job until release. */
    union {
        uint32_t words[AI_MAX_OUTPUT_BYTES / 4];
        float floats[AI_MAX_OUTPUT_BYTES / 4];
        uint8_t bytes[AI_MAX_OUTPUT_BYTES];
    } storage;

    ai_output_t output;
} ai_job_t;

const char *ai_status_name(ai_status_t s);
const char *ai_dtype_name(ai_dtype_t dtype);
ai_status_t ai_tensor_validate(const ai_tensor_desc_t *d, uint32_t bytes);
void ai_init(void);
/* Call until terminal before starting HTTP. Advances one bounded startup slice
 * and cancels backend preparation if its five-second deadline expires. */
ai_status_t ai_prepare(uint32_t now_ms);
/* Input is borrowed and must remain immutable until job release. */
ai_status_t ai_submit(const ai_model_t *m, ai_input_t input, const char *backend, uint32_t now_ms,
                      ai_job_t **out);
void ai_step(uint32_t now_ms);
void ai_release(ai_job_t *job);
#endif
