/* Module: EthernetLite/lwIP adapter ownership and the single network-timer entry point. Hardware
 * defaults are configured in network.h. */
#include "network.h"
#include "xparameters.h"
#include "xgpio_l.h"
#include "xil_printf.h"
#include "lwip/init.h"
#include "lwip/timeouts.h"
#include "netif/xadapter.h"
#if NO_SYS != 1 || NO_SYS_NO_TIMERS || LWIP_DHCP || !LWIP_TCP
#error "Use standalone RAW lwIP with sys_check_timeouts and static IPv4"
#endif
static struct netif ethernet;
static unsigned char mac[] = {NETWORK_MAC};
static unsigned initialized;

/* Existing boot_status RTL: atomic 32-bit millisecond counter at 100 MHz. */
/* Provide lwIP with the hardware millisecond counter; unsigned subtraction handles wrap. */
u32_t sys_now(void)
{
    return XGpio_ReadReg(XPAR_BOOT_GPIO_BASEADDR, XGPIO_DATA2_OFFSET);
}

/* Expose the same timer to job deadlines and HTTP progress tracking. */
uint32_t network_uptime_ms(void)
{
    return sys_now();
}

#define SET_IP_INNER(p, a, b, c, d) IP4_ADDR(p, a, b, c, d)
#define SET_IP(p, address) SET_IP_INNER(p, address)

/* Initialize the static IPv4 interface and let the BSP adapter own Ethernet interrupts. */
int network_init(void)
{
    ip_addr_t ip, mask, gateway;
    SET_IP(&ip, NETWORK_IPV4);
    SET_IP(&mask, NETWORK_MASK);
    SET_IP(&gateway, NETWORK_GATEWAY);
    lwip_init();
    /* The SDT adapter registers/enables the INTC and EthernetLite interrupts,
     * programs the MAC and owns XEmacLite_Recv. No second RX owner is used. */
    if (!xemac_add(&ethernet, &ip, &mask, &gateway, mac, XPAR_AXI_ETHERNETLITE_0_BASEADDR))
        return -1;
    netif_set_default(&ethernet);
    netif_set_up(&ethernet);
    initialized = 1;
    xil_printf("lwIP %s port %u\r\n", ipaddr_ntoa(&ip), HTTP_PORT);
    return 0;
}

/* Report startup interface readiness; this is not continuous physical-link polling. */
unsigned network_ready(void)
{
    /* Adapter link flag is startup state, not a continuously sampled PHY link. */
    return initialized && netif_is_up(&ethernet) && netif_is_link_up(&ethernet) &&
           !ip4_addr_isany_val(*netif_ip4_addr(&ethernet));
}

/* Drain received frames and run the sole lwIP timeout dispatcher. */
void network_step(void)
{
    xemacif_input(&ethernet);
    sys_check_timeouts(); /* Sole TCP/ARP timer owner. */
}
