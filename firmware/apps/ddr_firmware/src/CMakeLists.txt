# DDR application source list and preserved standalone BSP/linker integration. Web assets and model parameters are linked into the image.
cmake_minimum_required(VERSION 3.16)
project(ddr_firmware LANGUAGES C ASM)
set(APP_SOURCES main.c network/network.c network/http_parser.c network/http_server.c
    api/api_routes.c inference/inference.c inference/model_registry.c
    inference/cpu_backend.c inference/fpga_backend.c inference/ai_tile_io.c
    inference/lenet_weights.c web/web_resources.c)
set(APP_LIBRARIES lwip220)
include(application.cmake)
target_include_directories(ddr_firmware.elf PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
# Semicolon-separated definitions allow address overrides without editing code:
# -DAPP_DEFINITIONS=NETWORK_IPV4=192,168,2,50;HTTP_PORT=8080
target_compile_definitions(ddr_firmware.elf PRIVATE ${APP_DEFINITIONS})
# Optimize the bounded transfer loops for speed. Keep the network, boot and
# shared runtime compiler settings unchanged. Disable loop-to-libc rewriting
# here so simple byte movement cannot introduce new BSP memcpy/memset paths.
set_source_files_properties(inference/fpga_backend.c PROPERTIES
    COMPILE_OPTIONS "-O2;-fno-tree-loop-distribute-patterns")
