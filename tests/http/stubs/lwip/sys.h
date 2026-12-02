/* Purpose: Controllable test clock interface used to trigger deterministic deadlines. */
#ifndef TEST_LWIP_SYS_H
#define TEST_LWIP_SYS_H
#include <stdint.h>
uint32_t sys_now(void);
#endif
