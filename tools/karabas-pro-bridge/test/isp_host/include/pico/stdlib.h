// host stand: the pico-sdk calls isp.c uses (mock.c)
#pragma once
#include <stdbool.h>
#include <stdint.h>
void sleep_ms(uint32_t ms);
void sleep_us(uint64_t us);
void busy_wait_at_least_cycles(uint32_t n);
