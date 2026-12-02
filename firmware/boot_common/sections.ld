/* Module: Common application section placement included by the loader/application-specific linker scripts. */
/* Standalone MicroBlaze CRT contract shared by the BRAM and DDR linkers. */
ENTRY(_start)
PHDRS {
  code PT_LOAD FLAGS(5);
  data PT_LOAD FLAGS(6);
}
SECTIONS {
  .vectors.reset ORIGIN(ram) : { KEEP(*(.vectors.reset)) } >ram :code
  .vectors.sw_exception ORIGIN(ram)+0x08 : { KEEP(*(.vectors.sw_exception)) } >ram :code
  .vectors.interrupt ORIGIN(ram)+0x10 : { KEEP(*(.vectors.interrupt)) } >ram :code
  .vectors.hw_exception ORIGIN(ram)+0x20 : { KEEP(*(.vectors.hw_exception)) } >ram :code
  .text ORIGIN(ram)+0x50 : { *(.text .text.* .gnu.linkonce.t.*) } >ram :code
  .init : { KEEP(*(.init)) } >ram :code
  .fini : { KEEP(*(.fini)) } >ram :code

  .rodata ALIGN(8) : {
    __rodata_start = .;
    *(.rodata .rodata.* .gnu.linkonce.r.*)
    __rodata_end = .;
  } >ram :data
  .ctors : {
    __CTOR_LIST__ = .; ___CTORS_LIST___ = .;
    KEEP(*crtbegin.o(.ctors)) KEEP(*(EXCLUDE_FILE(*crtend.o) .ctors))
    KEEP(*(SORT(.ctors.*))) KEEP(*(.ctors))
    __CTOR_END__ = .; ___CTORS_END___ = .;
  } >ram :data
  .dtors : {
    __DTOR_LIST__ = .; ___DTORS_LIST___ = .;
    KEEP(*crtbegin.o(.dtors)) KEEP(*(EXCLUDE_FILE(*crtend.o) .dtors))
    KEEP(*(SORT(.dtors.*))) KEEP(*(.dtors))
    __DTOR_END__ = .; ___DTORS_END___ = .;
  } >ram :data
  .init_array : { KEEP(*(SORT(.init_array.*))) KEEP(*(.init_array)) } >ram :data
  .fini_array : { KEEP(*(SORT(.fini_array.*))) KEEP(*(.fini_array)) } >ram :data
  .drvcfg_sec ALIGN(8) : {
    __drvcfgsecdata_start = .; KEEP(*(.drvcfg_sec)) __drvcfgsecdata_end = .;
    __drvcfgsecdata_size = __drvcfgsecdata_end - __drvcfgsecdata_start;
  } >ram :data
  .sdata2 ALIGN(8) : {
    __sdata2_start = .; *(.sdata2 .sdata2.* .gnu.linkonce.s2.*)
    . = ALIGN(4); __sdata2_end = .;
  } >ram :data
  .sbss2 (NOLOAD) : {
    __sbss2_start = .; *(.sbss2 .sbss2.* .gnu.linkonce.sb2.*)
    . = ALIGN(4); __sbss2_end = .;
  } >ram :data
  .data ALIGN(8) : {
    __data_start = .; *(.data .data.* .gnu.linkonce.d.*)
    *(.got .got1 .got2 .jcr .eh_frame .eh_frame.* .gcc_except_table*)
    __data_end = .;
  } >ram :data
  .sdata ALIGN(8) : {
    __sdata_start = .; *(.sdata .sdata.* .gnu.linkonce.s.*) __sdata_end = .;
  } >ram :data
  .sbss (NOLOAD) : {
    . = ALIGN(4); __sbss_start = .; *(.sbss .sbss.* .gnu.linkonce.sb.*)
    . = ALIGN(4); __sbss_end = .;
  } >ram :data
  .bss (NOLOAD) : {
    . = ALIGN(4); __bss_start = .; *(.bss .bss.* .gnu.linkonce.b.*) *(COMMON)
    . = ALIGN(8); __bss_end = .;
  } >ram :data
  _SDA_BASE_ = __sdata_start + ((__sbss_end - __sdata_start) / 2);
  _SDA2_BASE_ = __sdata2_start + ((__sbss2_end - __sdata2_start) / 2);
  .heap (NOLOAD) : {
    . = ALIGN(8); _heap = .; _heap_start = .; . += _HEAP_SIZE; _heap_end = .;
  } >ram :data
  .stack (NOLOAD) : {
    . = ALIGN(8); _stack_end = .; . += _STACK_SIZE; _stack = .; __stack = .;
  } >ram :data
  _end = .;
  /DISCARD/ : { *(.note.gnu.build-id .note.GNU-stack) }
  ASSERT(SIZEOF(.vectors.reset) > 0 && SIZEOF(.vectors.interrupt) > 0, "missing CRT vectors")
  ASSERT(_end <= ORIGIN(ram) + LENGTH(ram), "runtime exceeds physical RAM")
}
