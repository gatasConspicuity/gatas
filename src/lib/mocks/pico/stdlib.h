#pragma once

#include <stdint.h>
#include <stdio.h>
#include "../pico.h"
#include "../hardware/gpio.h"
#include "time.h"

inline void gpio_put(uint, bool) {}
void sleep_ms(uint32_t);

