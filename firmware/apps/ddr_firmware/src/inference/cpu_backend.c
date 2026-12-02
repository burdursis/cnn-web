#include "backend.h"
#include <string.h>
static int supports(const ai_model_t *m)
{
    return m && m->diagnostic && !strcmp(m->id, "tensor-diagnostic");
}
static ai_status_t start(ai_job_t *j)
{
    j->crc = UINT32_MAX;
    j->cursor = j->sum = 0;
    return AI_BUSY;
}
static ai_status_t step(ai_job_t *j)
{
    uint32_t end = j->cursor + 64;
    const uint8_t *data = j->input.data;
    if (end > j->input.size) end = j->input.size;
    for (; j->cursor < end; ++j->cursor) {
        uint8_t b = data[j->cursor];
        j->sum += b;
        j->crc ^= b;
        for (unsigned bit = 0; bit < 8; ++bit)
            j->crc = (j->crc >> 1) ^ (0xedb88320u & (0u - (j->crc & 1u)));
    }
    if (j->cursor != j->input.size) return AI_BUSY;
    j->storage.words[0] = ~j->crc;
    j->storage.words[1] = j->sum;
    j->output.size = 8;
    return AI_OK;
}
static void cancel(ai_job_t *j) { (void)j; }
const ai_backend_t ai_cpu_backend = { "cpu", 1, 1, AI_MAX_RANK,
    1u << AI_DTYPE_UINT8, AI_MAX_INPUT_BYTES, AI_MAX_OUTPUT_BYTES, supports, start, step, cancel, NULL };
