/* Module: Read-only model discovery interface used by API routes and backend selection. */
#ifndef MODEL_REGISTRY_H
#define MODEL_REGISTRY_H
#include "inference.h"
size_t ai_model_count(void);
const ai_model_t *ai_model_at(size_t i);
const ai_model_t *ai_model_find(const char *id);
#endif
