/* Module: DDR application memory map. BRAM remains owned by the bootloader; heap, stack and application storage stay inside the DDR aperture. */
MEMORY { ram (rwx) : ORIGIN = 0x80000000, LENGTH = 128M }
_HEAP_SIZE = 1M;
_STACK_SIZE = 64K;
INCLUDE sections.ld
