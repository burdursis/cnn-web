/* Module: Backend lifecycle and admission contract. A backend must return promptly and quiesce
 * hardware before cancellation completes. */
#ifndef AI_BACKEND_H
#define AI_BACKEND_H
#include "inference.h"

/* Every operation must return promptly. step performs a bounded work slice.
 * cancel must stop hardware access before borrowed input/output is released.
 * Classification backends must also set has_classification/predicted_class;
 * the API serializes that decision instead of running another CPU argmax. */
typedef struct ai_backend {
    const char *name;
    unsigned available, asynchronous, max_rank;
    uint32_t dtype_mask, max_input_bytes, max_output_bytes;
    int (*supports)(const ai_model_t *m);
    ai_status_t (*start)(ai_job_t *job);
    ai_status_t (*step)(ai_job_t *job);
    void (*cancel)(ai_job_t *job);
    int (*ready)(void);                    /* Optional admission check; false returns AI_BUSY. */
    ai_status_t (*prepare)(ai_job_t *job); /* Optional bounded startup work, before HTTP listens. */
} ai_backend_t;

extern const ai_backend_t ai_cpu_backend, ai_fpga_backend;
size_t ai_backend_count(void);
const ai_backend_t *ai_backend_at(size_t i);
const ai_backend_t *ai_select_backend(const ai_model_t *m, const char *name);
#endif
