/* Module: Hardware access boundary. Use the XSA-generated base address; builds without the
 * peripheral perform no MMIO probe. */
#include "ai_tile_io.h"
/* Thin hardware-access layer. Networking, HTTP, and LeNet arithmetic do not belong here. Use
 * the XSA-generated base address instead of guessing a physical address. */
#if defined(__MICROBLAZE__)
#include "xparameters.h"
#include "xil_io.h"
#endif
#ifndef AI_TILE_EMULATE
#if defined(XPAR_AI_TILE_0_BASEADDR)
/* Read one register through the generated MMIO base; host/no-hardware builds return zero. */
uint32_t ai_tile_read(uint32_t offset)
{
    return Xil_In32(XPAR_AI_TILE_0_BASEADDR + offset);
}

/* Write one register; only the target build accesses the peripheral. */
void ai_tile_write(uint32_t offset, uint32_t value)
{
    Xil_Out32(XPAR_AI_TILE_0_BASEADDR + offset, value);
}

/* Probe ID/version/capabilities so incompatible hardware cannot advertise inference. */
int ai_tile_present(void)
{
    return ai_tile_read(AI_TILE_ID) == 0x41493634u && ai_tile_read(AI_TILE_ABI) == 1 &&
           ai_tile_read(AI_TILE_CAPABILITIES) == 3 && ai_tile_read(AI_TILE_MAC_COUNT) == 64 &&
           ai_tile_read(AI_TILE_MAX_K) == 256;
}
#else
/* Read one register through the generated MMIO base; host/no-hardware builds return zero. */
uint32_t ai_tile_read(uint32_t offset)
{
    (void)offset;
    return 0;
}

/* Write one register; only the target build accesses the peripheral. */
void ai_tile_write(uint32_t offset, uint32_t value)
{
    (void)offset;
    (void)value;
}

/* Probe ID/version/capabilities so incompatible hardware cannot advertise inference. */
int ai_tile_present(void)
{
    return 0;
}
#endif
#endif
