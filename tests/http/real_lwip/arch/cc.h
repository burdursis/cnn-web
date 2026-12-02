/* Purpose: Host platform types and diagnostics for compiling the real BSP lwIP core in the protocol harness. */
#ifndef HOST_LWIP_CC_H
#define HOST_LWIP_CC_H
#include <stdint.h>
#include <sys/types.h>
#include <stdio.h>
#include <stdlib.h>
#define BYTE_ORDER 1234
#define PACK_STRUCT_STRUCT __attribute__((packed))
#define SYS_ARCH_DECL_PROTECT(level) unsigned long level
#define SYS_ARCH_PROTECT(level) do { (level) = 0; } while (0)
#define SYS_ARCH_UNPROTECT(level) do { (void)(level); } while (0)
#define LWIP_PLATFORM_DIAG(x) do { fprintf(stderr, "lwIP: "); printf x; } while (0)
#define LWIP_PLATFORM_ASSERT(x) do { fprintf(stderr, "lwIP assert: %s\n", x); abort(); } while (0)
#endif
