#pragma once

#include "image.h"

uint32_t milliseconds(void);

void message(const char *text);
void hex32(uint32_t value);

enum boot_error flash_probe(void);
