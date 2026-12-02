#include "backend.h"
/* Deliberately no MMIO: this bitstream contains no accelerator. */
static int supports(const ai_model_t *m) { (void)m; return 0; }
static ai_status_t unsupported(ai_job_t *j) { (void)j; return AI_UNSUPPORTED; }
static void cancel(ai_job_t *j) { (void)j; }
const ai_backend_t ai_fpga_backend = { "fpga", 0, 1, AI_MAX_RANK,
    0, 0, 0, supports, unsupported, unsupported, cancel };
