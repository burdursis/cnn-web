#include "ai_tile_io.h"
#if defined(__MICROBLAZE__)
#include "xparameters.h"
#include "xil_io.h"
#endif
#ifndef AI_TILE_EMULATE
#if defined(XPAR_AI_TILE_0_BASEADDR)
uint32_t ai_tile_read(uint32_t offset) { return Xil_In32(XPAR_AI_TILE_0_BASEADDR + offset); }
void ai_tile_write(uint32_t offset, uint32_t value) { Xil_Out32(XPAR_AI_TILE_0_BASEADDR + offset, value); }
int ai_tile_present(void)
{
    return ai_tile_read(0) == 0x41493634u && ai_tile_read(4) == 1 &&
        ai_tile_read(8) == 3 && ai_tile_read(0x28) == 64 && ai_tile_read(0x30) == 256;
}
#else
uint32_t ai_tile_read(uint32_t offset) { (void)offset; return 0; }
void ai_tile_write(uint32_t offset, uint32_t value) { (void)offset; (void)value; }
int ai_tile_present(void) { return 0; }
#endif
#endif
