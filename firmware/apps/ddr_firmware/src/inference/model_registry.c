/* Module: Trusted static model metadata. Registry entries describe raw transport and signed output
 * tensors without changing pretrained parameters. */
#include "model_registry.h"
#include <string.h>
/* Input describes raw pixel transport; output describes signed Q1.7 logits. */
static const ai_model_t models[] = {{"mnist",
                                     "LeNet-5 Q1.7 / 64-MAC FPGA",
                                     "mnist-lenet5-u8-q17-v1",
                                     "NHWC",
                                     "classification",
                                     {AI_DTYPE_UINT8, 4, {1, 28, 28, 1}, 784, 1.0f / 255.0f, 0},
                                     {AI_DTYPE_INT8, 2, {1, 10, 0, 0}, 10, 1.0f / 128.0f, 0},
                                     0},
                                    {"tensor-diagnostic",
                                     "Tensor integrity test (not inference)",
                                     "mnist-u8-v1",
                                     "NHWC",
                                     "crc32_sum",
                                     {AI_DTYPE_UINT8, 4, {1, 28, 28, 1}, 784, 1.0f / 255.0f, 0},
                                     {AI_DTYPE_UINT32, 1, {2, 0, 0, 0}, 8, 1.0f, 0},
                                     1}};

/* Return the number of trusted built-in model descriptors. */
size_t ai_model_count(void)
{
    return sizeof models / sizeof models[0];
}

/* Read metadata by index without exposing mutable registry storage. */
const ai_model_t *ai_model_at(size_t i)
{
    return i < ai_model_count() ? &models[i] : NULL;
}

/* Resolve an API model ID to its static descriptor. */
const ai_model_t *ai_model_find(const char *id)
{
    if (id)
        for (size_t i = 0; i < ai_model_count(); ++i)
            if (!strcmp(id, models[i].id))
                return &models[i];
    return NULL;
}
