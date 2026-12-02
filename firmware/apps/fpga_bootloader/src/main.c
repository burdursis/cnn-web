/* Module: Boot control flow: identify flash, wait for DDR, validate/load the application and hand off through preserved BRAM vectors. */
#include "board.h"
#include "boot_layout.h"

#include "xparameters.h"
#include "xgpio_l.h"
#include "xintc_l.h"
#include "xuartlite_l.h"
#include "xil_cache.h"
#include "xil_exception.h"

#define UART   XPAR_AXI_UARTLITE_0_BASEADDR
#define INTC   XPAR_MICROBLAZE_0_AXI_INTC_BASEADDR
#define STATUS XPAR_BOOT_GPIO_BASEADDR

#define DDR_TIMEOUT_MS 5000u

volatile uint32_t boot_app_ready;

extern _Noreturn void boot_enter(uint32_t entry);

/* Read the existing hardware timer used for bounded startup waits. */
uint32_t milliseconds(void)
{
    return XGpio_ReadReg(STATUS, XGPIO_DATA2_OFFSET);
}

/* Emit one UART character using the minimal loader output path. */
static void putch(char ch)
{
    for (unsigned polls = 0; polls < 100000; ++polls) {
        if (!XUartLite_IsTransmitFull(UART)) {
            XUartLite_WriteReg(UART, XUL_TX_FIFO_OFFSET, (uint8_t)ch);
            break;
        }
    }
}

/* Write a constant diagnostic string without depending on application runtime state. */
void message(const char *text)
{
    while (*text) {
        putch(*text++);
    }
}

/* Print fixed-width hexadecimal diagnostics without a large printf dependency. */
void hex32(uint32_t value)
{
    static const char digits[] = "0123456789ABCDEF";

    for (int shift = 28; shift >= 0; shift -= 4) {
        putch(digits[(value >> shift) & 15u]);
    }
}

/* Report a specific loader failure and remain in the recoverable BRAM program. */
static _Noreturn void fail(enum boot_error code)
{
    static const char *const reasons[] = {
        [BOOT_OK]         = "ok",
        [BAD_MAGIC]       = "magic",
        [BAD_VERSION]     = "version/header size",
        [BAD_SIZE]        = "image size",
        [BAD_ADDRESS]     = "destination",
        [BAD_ENTRY]       = "entry",
        [BAD_HEADER_CRC]  = "header CRC",
        [BAD_FLAGS]       = "flags/reserved",
        [BAD_PAYLOAD_CRC] = "flash payload CRC",
        [BAD_DDR_CRC]     = "DDR readback CRC",
        [SPI_TIMEOUT]     = "SPI timeout",
        [SPI_FAULT]       = "SPI status",
        [UNKNOWN_FLASH]   = "flash ID",
        [DDR_TIMEOUT]     = "DDR calibration timeout",
        [CPU_TRAP]        = "CPU exception before handoff",
        [APP_RETURNED]    = "application returned"
    };

    message("BOOT ERROR ");
    hex32(code);
    message(" ");
    message(reasons[code]);
    message("\r\n");

    for (;;) {
        __asm__ volatile ("nop");
    }
}

/* Stop when an exception occurs before the application handoff is valid. */
_Noreturn void boot_vector_fault(void)
{
    fail(CPU_TRAP);
}

/* Handle an unexpected return from the application entry point. */
_Noreturn void boot_returned(void)
{
    fail(APP_RETURNED);
}

/* Bring up flash/DDR, validate and copy the image, enable forwarding and branch to its entry. */
int main(void)
{
    Xil_ExceptionDisable();
    XIntc_Out32(INTC + XIN_IER_OFFSET, 0);
    XIntc_Out32(INTC + XIN_MER_OFFSET, 0);
    XIntc_Out32(INTC + XIN_IAR_OFFSET, 0xffffffffu);

#if XPAR_MICROBLAZE_USE_DCACHE
    Xil_DCacheFlush();
    Xil_DCacheDisable();
#endif

#if XPAR_MICROBLAZE_USE_ICACHE
    Xil_ICacheDisable();
    Xil_ICacheInvalidate();
#endif

    message("\r\nFPGA BOOTLOADER\r\n");

    uint32_t start = milliseconds();
    while (!(XGpio_ReadReg(STATUS, XGPIO_DATA_OFFSET) & 1u)) {
        if (milliseconds() - start >= DDR_TIMEOUT_MS) {
            fail(DDR_TIMEOUT);
        }
    }
    message("DDR calibrated\r\n");

    enum boot_error error = flash_probe();
    if (error != BOOT_OK) {
        fail(error);
    }

    struct boot_image_header header;
    error = flash_read(BOOT_APP_OFFSET, (uint8_t *)&header, sizeof header);
    if (error != BOOT_OK) {
        fail(error);
    }

    struct boot_image image;
    error = image_decode(&header, &image);
    if (error != BOOT_OK) {
        fail(error);
    }

    message("HEADER OK bytes ");
    hex32(image.payload_bytes);
    message("\r\n");

    volatile uint8_t *destination = (volatile uint8_t *)(uintptr_t)image.load_address;
    error = image_copy(&image, destination);
    if (error != BOOT_OK) {
        fail(error);
    }

    message("FLASH AND DDR CRC OK entry ");
    hex32(image.entry_point);
    message("\r\n");

    boot_app_ready = 1;
    boot_enter(image.entry_point);
}
