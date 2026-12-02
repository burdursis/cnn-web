#include "model_registry.h"
#include <string.h>
/* Quantization describes the transport tensor, not unvalidated future weights. */
static const ai_model_t models[] = {
    { "mnist", "MNIST (weights unavailable)", "mnist-u8-v1", "NHWC", "classification",
      { AI_DTYPE_UINT8, 4, {1, 28, 28, 1}, 784, 1.0f / 255.0f, 0 },
      { AI_DTYPE_FP32, 2, {1, 10, 0, 0}, 40, 1.0f, 0 }, 0 },
    { "tensor-diagnostic", "Tensor integrity test (not inference)", "mnist-u8-v1", "NHWC", "crc32_sum",
      { AI_DTYPE_UINT8, 4, {1, 28, 28, 1}, 784, 1.0f / 255.0f, 0 },
      { AI_DTYPE_UINT32, 1, {2, 0, 0, 0}, 8, 1.0f, 0 }, 1 }
};
size_t ai_model_count(void) { return sizeof models / sizeof models[0]; }
const ai_model_t *ai_model_at(size_t i) { return i < ai_model_count() ? &models[i] : NULL; }
const ai_model_t *ai_model_find(const char *id)
{
    if (id) for (size_t i = 0; i < ai_model_count(); ++i)
        if (!strcmp(id, models[i].id)) return &models[i];
    return NULL;
}
