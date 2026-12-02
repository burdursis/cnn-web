# Shared standalone compiler/linker setup; individual applications provide sources and memory layouts.
# The Vitis domain supplies the target compiler flags, Xilinx.spec and BSP paths.
add_executable(${PROJECT_NAME}.elf ${APP_SOURCES})
set_target_properties(${PROJECT_NAME}.elf PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED YES
    LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/lscript.ld;${CMAKE_CURRENT_SOURCE_DIR}/sections.ld")
target_compile_options(${PROJECT_NAME}.elf PRIVATE -Os -Wall -Wextra -ffunction-sections -fdata-sections)
target_link_directories(${PROJECT_NAME}.elf PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" ${CMAKE_LIBRARY_PATH})
target_link_options(${PROJECT_NAME}.elf PRIVATE "-T${CMAKE_CURRENT_SOURCE_DIR}/lscript.ld"
    "-Wl,-Map=${PROJECT_NAME}.map" -Wl,--gc-sections -Wl,--build-id=none)
target_link_libraries(${PROJECT_NAME}.elf PRIVATE -Wl,--start-group ${APP_LIBRARIES}
    xilstandalone xiltimer xil gloss gcc c -Wl,--end-group)
