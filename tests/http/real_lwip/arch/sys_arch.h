/* Purpose: Single-threaded host interrupt/protection interface; target ISR behavior is not emulated here. */
#ifndef HOST_LWIP_SYS_ARCH_H
#define HOST_LWIP_SYS_ARCH_H
typedef unsigned long sys_prot_t;
#define SYS_ARCH_PROTECT(level) do { (level) = 0; } while (0)
#define SYS_ARCH_UNPROTECT(level) do { (void)(level); } while (0)
#endif
