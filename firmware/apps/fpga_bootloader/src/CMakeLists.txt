# Build the BRAM loader and wrap exception entries with the assembly forwarding veneers.
cmake_minimum_required(VERSION 3.16)
project(fpga_bootloader LANGUAGES C ASM)
set(APP_SOURCES main.c image.c flash.c handoff.S)
include(application.cmake)
target_link_options(fpga_bootloader.elf PRIVATE
    -Wl,--wrap=_exception_handler,--wrap=_interrupt_handler,--wrap=_hw_exception_handler)
