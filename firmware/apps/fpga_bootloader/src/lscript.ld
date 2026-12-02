/* Module: BRAM-only loader layout and stack bounds; the DDR application has a separate linker map. */
MEMORY {
    ram (rwx) : ORIGIN = 0, LENGTH = 128K
}

_HEAP_SIZE = 0;
_STACK_SIZE = 4096;

INCLUDE sections.ld
