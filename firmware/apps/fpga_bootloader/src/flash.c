/* Module: Bounded AXI Quad SPI transactions using standard x1 flash commands. Validate device identity and time out instead of spinning forever. */
#include "board.h"
#include "boot_layout.h"

#include "xparameters.h"
#include "xspi_l.h"

#define SPI XPAR_AXI_QUAD_SPI_0_BASEADDR

#define CONTROL (XSP_CR_MASTER_MODE_MASK | XSP_CR_MANUAL_SS_MASK | XSP_CR_ENABLE_MASK)
#define IDLE    (CONTROL | XSP_CR_TRANS_INHIBIT_MASK)
#define RESET_FIFOS (XSP_CR_TXFIFO_RESET_MASK | XSP_CR_RXFIFO_RESET_MASK)

#define FIFO_BYTES 16u
#define SPI_TIMEOUT_MS 20u

/* Five bytes returned by the FL-S Read Identification command. */
struct jedec_id {
    uint8_t manufacturer;
    uint8_t memory_type;
    uint8_t capacity;
    uint8_t family;
    uint8_t sector_architecture;
};

_Static_assert(sizeof(struct jedec_id) == 5, "Unexpected JEDEC ID size");

/* Leave the SPI controller inhibited with chip select released between transactions. */
static void idle(void)
{
    XSpi_WriteReg(SPI, XSP_CR_OFFSET, IDLE);
    XSpi_WriteReg(SPI, XSP_SSR_OFFSET, 0xffffffffu);
}

/* Keep chip select asserted across FIFO batches until the last byte arrives. */
/* Exchange bounded FIFO chunks with an explicit timeout; never assume completion without checking status. */
static enum boot_error transaction(const uint8_t *command, size_t command_bytes,
                                   uint8_t *data, size_t data_bytes)
{
    const size_t total = command_bytes + data_bytes;
    size_t position = 0;

    XSpi_WriteReg(SPI, XSP_SSR_OFFSET, 0xfffffffeu);

    while (position < total) {
        size_t count = total - position;
        if (count > FIFO_BYTES) {
            count = FIFO_BYTES;
        }

        for (size_t i = 0; i < count; ++i) {
            size_t index = position + i;
            uint32_t tx = index < command_bytes ? command[index] : 0xffu;
            XSpi_WriteReg(SPI, XSP_DTR_OFFSET, tx);
        }

        XSpi_WriteReg(SPI, XSP_CR_OFFSET, CONTROL);
        uint32_t start = milliseconds();

        for (size_t i = 0; i < count; ++i) {
            while (XSpi_ReadReg(SPI, XSP_SR_OFFSET) & XSP_SR_RX_EMPTY_MASK) {
                if (XSpi_ReadReg(SPI, XSP_IISR_OFFSET) & XSP_INTR_DFT_MASK) {
                    idle();
                    return SPI_FAULT;
                }

                if (milliseconds() - start >= SPI_TIMEOUT_MS) {
                    idle();
                    return SPI_TIMEOUT;
                }
            }

            uint8_t rx = (uint8_t)XSpi_ReadReg(SPI, XSP_DRR_OFFSET);
            size_t index = position + i;

            if (index >= command_bytes) {
                data[index - command_bytes] = rx;
            }
        }

        XSpi_WriteReg(SPI, XSP_CR_OFFSET, IDLE);
        position += count;
    }

    idle();
    return (XSpi_ReadReg(SPI, XSP_IISR_OFFSET) & XSP_INTR_DFT_MASK) ? SPI_FAULT : BOOT_OK;
}

/* Read device identity and select supported 16 MiB standard-read behavior. */
enum boot_error flash_probe(void)
{
    XSpi_WriteReg(SPI, XSP_SRR_OFFSET, XSP_SRR_RESET_MASK);
    XSpi_WriteReg(SPI, XSP_DGIER_OFFSET, 0);
    XSpi_WriteReg(SPI, XSP_IIER_OFFSET, 0);
    XSpi_WriteReg(SPI, XSP_CR_OFFSET, IDLE | RESET_FIFOS);

    uint32_t start = milliseconds();
    while (XSpi_ReadReg(SPI, XSP_CR_OFFSET) & RESET_FIFOS) {
        if (milliseconds() - start >= SPI_TIMEOUT_MS) {
            return SPI_TIMEOUT;
        }
    }

    idle();

    /* The first RDID clocks STARTUPE2. Use the second reply after CS is released. */
    const uint8_t read_id = 0x9f;
    struct jedec_id id;
    uint8_t *id_bytes = (uint8_t *)&id;

    enum boot_error error = transaction(&read_id, sizeof read_id, id_bytes, sizeof id);
    if (error != BOOT_OK) {
        return error;
    }

    error = transaction(&read_id, sizeof read_id, id_bytes, sizeof id);
    if (error != BOOT_OK) {
        return error;
    }

    message("JEDEC ");
    hex32(((uint32_t)id.manufacturer << 16) | ((uint32_t)id.memory_type << 8) | id.capacity);
    message(" extended ");
    hex32(((uint32_t)id.family << 8) | id.sector_architecture);
    message("\r\n");

    if (id.manufacturer != 0x01 || id.memory_type != 0x20 || id.capacity != 0x18) {
        return UNKNOWN_FLASH;
    }

    if (id.family != 0x4d || (id.sector_architecture != 0 && id.sector_architecture != 1)) {
        return UNKNOWN_FLASH;
    }

    /* The FL127S identifies its parameter table with the ASCII signature "SFDP". */
    const uint8_t read_sfdp[] = {0x5a, 0, 0, 0, 0};
    uint8_t signature[4];

    error = transaction(read_sfdp, sizeof read_sfdp, signature, sizeof signature);
    if (error != BOOT_OK) {
        return error;
    }

    if (signature[0] == 'S' && signature[1] == 'F' &&
        signature[2] == 'D' && signature[3] == 'P') {
        message("S25FL127S 16 MiB\r\n");
    } else {
        message("FL-S 16 MiB, no SFDP signature\r\n");
    }

    return BOOT_OK;
}

/* Read a bounded byte range using the preserved x1 flash command path. */
enum boot_error flash_read(uint32_t address, uint8_t *dest, size_t size)
{
    if (address < BOOT_APP_OFFSET || address >= BOOT_APP_LIMIT ||
        size > BOOT_APP_LIMIT - address) {
        return BAD_SIZE;
    }

    const uint8_t command[] = {
        0x03,
        (uint8_t)(address >> 16),
        (uint8_t)(address >> 8),
        (uint8_t)address
    };

    return transaction(command, sizeof command, dest, size);
}
