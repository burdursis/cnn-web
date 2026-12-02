/* Module: Portable boot image validation: decode little-endian headers, check ranges/CRC and load only a valid application into DDR. */
#include "image.h"

#include "boot_layout.h"

#define BOOT_IMAGE_MAGIC 0x4942374eu  /* ASCII "N7BI" as a little-endian word */
#define VECTOR_TABLE_BYTES 0x28u

/* Decode an unaligned little-endian header field without native structure casting. */
static uint16_t read_le16(const uint8_t bytes[2])
{
    return (uint16_t)bytes[0] | (uint16_t)bytes[1] << 8;
}

/* Decode a 32-bit header field independently of host/target alignment. */
static uint32_t read_le32(const uint8_t bytes[4])
{
    return (uint32_t)bytes[0]
         | (uint32_t)bytes[1] << 8
         | (uint32_t)bytes[2] << 16
         | (uint32_t)bytes[3] << 24;
}

/* CRC-32/ISO-HDLC, reflected polynomial. Complement at both API boundaries. */
/* Update the portable ISO-HDLC CRC used by both packer and loader. */
uint32_t crc32_update(uint32_t state, const volatile uint8_t *data, size_t size)
{
    uint32_t crc = ~state;

    while (size--) {
        crc ^= *data++;

        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    }

    return ~crc;
}

/* Reject incompatible headers, invalid flags, out-of-range spans and bad header CRC before copying. */
enum boot_error image_decode(const struct boot_image_header *header,
                             struct boot_image *image)
{
    if (read_le32(header->magic) != BOOT_IMAGE_MAGIC) {
        return BAD_MAGIC;
    }

    if (read_le16(header->version) != BOOT_IMAGE_VERSION ||
        read_le16(header->header_bytes) != BOOT_HEADER_BYTES) {
        return BAD_VERSION;
    }

    const uint32_t stored_crc = read_le32(header->header_crc32);
    const size_t crc_bytes = offsetof(struct boot_image_header, header_crc32);

    if (stored_crc != crc32_update(0, (const uint8_t *)header, crc_bytes)) {
        return BAD_HEADER_CRC;
    }

    if (read_le32(header->flags) != 0 ||
        read_le32(header->reserved[0]) != 0 ||
        read_le32(header->reserved[1]) != 0) {
        return BAD_FLAGS;
    }

    image->payload_bytes = read_le32(header->payload_bytes);
    image->load_address = read_le32(header->load_address);
    image->entry_point = read_le32(header->entry_point);
    image->executable_bytes = read_le32(header->executable_bytes);
    image->memory_bytes = read_le32(header->memory_bytes);
    image->payload_crc32 = read_le32(header->payload_crc32);

    const uint32_t max_payload = BOOT_APP_LIMIT - BOOT_APP_OFFSET - BOOT_HEADER_BYTES;

    if (image->executable_bytes < VECTOR_TABLE_BYTES ||
        image->executable_bytes > image->payload_bytes ||
        image->payload_bytes > max_payload ||
        image->payload_bytes > image->memory_bytes) {
        return BAD_SIZE;
    }

    if (image->load_address != BOOT_DDR_BASE ||
        image->memory_bytes > BOOT_DDR_LIMIT - image->load_address) {
        return BAD_ADDRESS;
    }

    /* The executable prefix must contain a full, aligned MicroBlaze instruction. */
    if ((image->entry_point & 3u) != 0 ||
        image->entry_point < image->load_address ||
        image->entry_point - image->load_address > image->executable_bytes - 4u) {
        return BAD_ENTRY;
    }

    return BOOT_OK;
}

/* A null destination checks the flash payload before the first DDR write. */
/* Read bounded chunks through the flash abstraction while validating or copying payload bytes. */
static enum boot_error stream(const struct boot_image *image, volatile uint8_t *dest)
{
    static uint8_t buffer[512];
    uint32_t crc = 0;
    uint32_t offset = 0;

    while (offset < image->payload_bytes) {
        size_t count = image->payload_bytes - offset;
        if (count > sizeof buffer) {
            count = sizeof buffer;
        }

        uint32_t address = BOOT_APP_OFFSET + BOOT_HEADER_BYTES + offset;
        enum boot_error error = flash_read(address, buffer, count);
        if (error != BOOT_OK) {
            return error;
        }

        crc = crc32_update(crc, buffer, count);

        if (dest != NULL) {
            for (size_t i = 0; i < count; ++i) {
                dest[offset + i] = buffer[i];
            }
        }

        offset += count;
    }

    return crc == image->payload_crc32 ? BOOT_OK : BAD_PAYLOAD_CRC;
}

/* Verify the payload and destination readback before reporting an executable DDR image. */
enum boot_error image_copy(const struct boot_image *image, volatile uint8_t *dest)
{
    enum boot_error error = stream(image, NULL);
    if (error != BOOT_OK) {
        return error;
    }

    error = stream(image, dest);
    if (error != BOOT_OK) {
        return error;
    }

    if (crc32_update(0, dest, image->payload_bytes) != image->payload_crc32) {
        return BAD_DDR_CRC;
    }

    /* Zero the trailing ELF memory, including NOBITS, heap and stack. */
    for (uint32_t i = image->payload_bytes; i < image->memory_bytes; ++i) {
        dest[i] = 0;
    }

    return BOOT_OK;
}
