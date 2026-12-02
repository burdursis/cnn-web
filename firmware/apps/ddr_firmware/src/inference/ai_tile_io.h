#ifndef AI_TILE_IO_H
#define AI_TILE_IO_H
#include <stdint.h>
int ai_tile_present(void);
uint32_t ai_tile_read(uint32_t offset);
void ai_tile_write(uint32_t offset, uint32_t value);
#endif
