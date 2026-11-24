#include <stdint.h>
#include "xparameters.h"
#include "xgpio_l.h"
#include "xil_printf.h"
#include "lwip/init.h"
#include "lwip/timeouts.h"
#include "netif/xadapter.h"

#if NO_SYS != 1 || NO_SYS_NO_TIMERS || LWIP_DHCP
#error "Use the standalone raw lwIP domain with timers and static IPv4"
#endif

static struct netif ethernet;
static unsigned char mac[] = {0x02, 0x12, 0x34, 0x56, 0x78, 0x9a};
static volatile uint32_t initialized = 0x75a7d002u;
static volatile uint32_t scratch[1024];

u32_t sys_now(void)
{
    return XGpio_ReadReg(XPAR_BOOT_GPIO_BASEADDR, XGPIO_DATA2_OFFSET);
}

static void halt(const char *reason)
{
    xil_printf("APPLICATION ERROR %s\r\n", reason);
    for (;;) {}
}

int main(void)
{
    xil_printf("DDR application entered\r\n");
    if (initialized != 0x75a7d002u || scratch[0] != 0 || scratch[1023] != 0)
        halt("CRT data/BSS");
    /* The original DDR probe, using linker-owned workspace inside .bss. */
    for (unsigned i = 0; i < 1024; ++i) scratch[i] = 0xa5a50000u ^ i;
    for (unsigned i = 0; i < 1024; ++i)
        if (scratch[i] != (0xa5a50000u ^ i)) halt("DDR readback");
    xil_printf("DDR2 TEST PASS\r\n");

    ip_addr_t ip, mask, gateway;
    IP4_ADDR(&ip, 192, 168, 1, 50);
    IP4_ADDR(&mask, 255, 255, 255, 0);
    IP4_ADDR(&gateway, 192, 168, 1, 1);
    lwip_init();
    if (!xemac_add(&ethernet, &ip, &mask, &gateway, mac, XPAR_AXI_ETHERNETLITE_0_BASEADDR))
        halt("EthernetLite init");
    netif_set_default(&ethernet);
    netif_set_up(&ethernet);
    xil_printf("lwIP 192.168.1.50/24\r\nAPPLICATION BOOT OK\r\n");
    for (;;) {
        xemacif_input(&ethernet);
        sys_check_timeouts();
    }
}
