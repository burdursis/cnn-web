/* Purpose: Minimal lwIP error definitions for isolated server callback tests; never linked into firmware. */
#ifndef TEST_LWIP_ERR_H
#define TEST_LWIP_ERR_H
typedef int err_t;
#define ERR_OK 0
#define ERR_MEM -1
#define ERR_BUF -2
#define ERR_ABRT -13
#define ERR_RST -14
#define ERR_RTE -4
#define ERR_USE -8
#endif
