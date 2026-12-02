/* Module: Boot image metadata and validation interface, shared by target loader and host compatibility tests. */
#pragma once

#include <stddef.h>
#include <stdint.h>

#define BOOT_HEADER_BYTES 48u
#define BOOT_IMAGE_VERSION 1u

/* Version 1 on flash. Each integer field holds its little-endian bytes. */
struct boot_image_header {
    uint8_t magic[4];
    uint8_t version[2];
    uint8_t header_bytes[2];

    uint8_t payload_bytes[4];
    uint8_t load_address[4];
    uint8_t entry_point[4];
    uint8_t executable_bytes[4];
    uint8_t memory_bytes[4];

    uint8_t payload_crc32[4];
    uint8_t flags[4];
    uint8_t reserved[2][4];
    uint8_t header_crc32[4];
};

_Static_assert(sizeof(struct boot_image_header) == BOOT_HEADER_BYTES,
               "Version 1 boot header must occupy 48 bytes");
_Static_assert(offsetof(struct boot_image_header, header_crc32) == 44,
               "Version 1 header CRC must cover the first 44 bytes");

/* Decoded values used to load and verify the DDR image. */
struct boot_image {
    uint32_t payload_bytes;
    uint32_t load_address;
    uint32_t entry_point;
    uint32_t executable_bytes;
    uint32_t memory_bytes;
    uint32_t payload_crc32;
};

/* These values are printed on UART and checked by the board tests. */
enum boot_error {
    BOOT_OK         = 0x00,
    BAD_MAGIC       = 0x01,
    BAD_VERSION     = 0x02,
    BAD_SIZE        = 0x03,
    BAD_ADDRESS     = 0x04,
    BAD_ENTRY       = 0x05,
    BAD_HEADER_CRC  = 0x06,
    BAD_FLAGS       = 0x07,
    BAD_PAYLOAD_CRC = 0x08,
    BAD_DDR_CRC     = 0x09,
    SPI_TIMEOUT     = 0x0a,
    SPI_FAULT       = 0x0b,
    UNKNOWN_FLASH   = 0x0c,
    DDR_TIMEOUT     = 0x0d,
    CPU_TRAP        = 0x0e,
    APP_RETURNED    = 0x0f
};

uint32_t crc32_update(uint32_t state, const volatile uint8_t *data, size_t size);

enum boot_error image_decode(const struct boot_image_header *header,
                             struct boot_image *image);
enum boot_error image_copy(const struct boot_image *image, volatile uint8_t *dest);
enum boot_error flash_read(uint32_t address, uint8_t *dest, size_t size);
