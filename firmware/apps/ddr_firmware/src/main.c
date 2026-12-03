/* Module: Application entry point: validate DDR/CRT state, initialize networking and advance
 * cooperative HTTP/inference work. */
#include <stdint.h>
#include "xil_printf.h"
#include "xparameters.h"
#include "xil_cache.h"
#include "network/network.h"
#include "network/http_server.h"
#include "inference/inference.h"
static volatile uint32_t initialized = 0x75a7d002u;
static volatile uint32_t scratch[1024];

/* Report a startup failure and stop before serving an invalid runtime. */
static void halt(const char *reason)
{
    xil_printf("APPLICATION ERROR %s\r\n", reason);
    for (;;) {
    }
}

/* Initialize once, then alternate network service and bounded inference work. */
int main(void)
{
#if XPAR_MICROBLAZE_USE_ICACHE
    Xil_ICacheInvalidate();
    Xil_ICacheEnable();
#endif
    xil_printf("DDR application entered\r\n");
    if (initialized != 0x75a7d002u || scratch[0] != 0 || scratch[1023] != 0)
        halt("CRT data/BSS");
    /* The original DDR probe, using linker-owned workspace inside .bss. */
    for (unsigned i = 0; i < 1024; ++i)
        scratch[i] = 0xa5a50000u ^ i;
    for (unsigned i = 0; i < 1024; ++i)
        if (scratch[i] != (0xa5a50000u ^ i))
            halt("DDR readback");
    xil_printf("DDR2 TEST PASS\r\n");

    if (network_init())
        halt("EthernetLite init");
    ai_init();
    xil_printf("INFERENCE PREPARE START\r\n");
    ai_status_t preparation;
    while ((preparation = ai_prepare(network_uptime_ms())) == AI_BUSY)
        network_step();
    if (preparation != AI_OK)
        halt("inference preparation");
    xil_printf("INFERENCE PREPARE OK\r\n");
    if (http_server_start(HTTP_PORT) != ERR_OK)
        halt("HTTP listen");
    xil_printf("HTTP READY\r\nAPPLICATION BOOT OK\r\n");
    for (;;) {
        network_step();
        http_server_step(network_uptime_ms(), network_ready());
    }
}
