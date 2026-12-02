/* Module: Assembly handoff and exception veneers: keep BRAM reset ownership while forwarding application exceptions to DDR. */
#include "boot_layout.h"

/* Each veneer preserves r12 and the architectural interrupt/exception return
   registers. BRAM retains ownership of reset for every future CPU reset. */
.section .bss
.balign 4
boot_saved_r12:
    .space 12

.text

.macro forward name, offset, scratch
.globl \name
\name:
    swi r12, r0, boot_saved_r12+\scratch
    lwi r12, r0, boot_app_ready
    beqi r12, boot_vector_fault
    lwi r12, r0, boot_saved_r12+\scratch
    brai BOOT_DDR_BASE+\offset
.endm

forward __wrap__exception_handler, 0x08, 0
forward __wrap__interrupt_handler, 0x10, 4
forward __wrap__hw_exception_handler, 0x20, 8

.globl boot_enter
boot_enter:
    mbar 1
    mbar 0
    la r15, r0, boot_unexpected_return-8
    bra r5

boot_unexpected_return:
    la r13, r0, _SDA_BASE_
    la r2, r0, _SDA2_BASE_
    la r1, r0, _stack-16
    brai boot_returned
