/* Module: Preserved standalone UART bring-up example. It is independent of the DDR HTTP/AI application. */
#include "xil_printf.h"
#include "sleep.h"

int main(void)
{
    xil_printf("MicroBlaze started!\r\n");

    unsigned int counter = 0;

    while (1) {
        xil_printf("Counter: %u\r\n", counter++);
        sleep(1);
    }

    return 0;
}