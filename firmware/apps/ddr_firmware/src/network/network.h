/* Module: Compile-time example network defaults and the narrow interface used by the application main loop. */
#ifndef NETWORK_H
#define NETWORK_H
#include <stdint.h>
/* Override with -DNETWORK_IPV4=192,168,2,50 etc. */
#ifndef NETWORK_IPV4
#define NETWORK_IPV4 192, 168, 1, 50
#endif
#ifndef NETWORK_MASK
#define NETWORK_MASK 255, 255, 255, 0
#endif
#ifndef NETWORK_GATEWAY
#define NETWORK_GATEWAY 192, 168, 1, 1
#endif
#ifndef NETWORK_MAC
#define NETWORK_MAC 0x02, 0x12, 0x34, 0x56, 0x78, 0x9a
#endif
#ifndef HTTP_PORT
#define HTTP_PORT 80
#endif
int network_init(void);
void network_step(void);
unsigned network_ready(void);
uint32_t network_uptime_ms(void);
#endif
