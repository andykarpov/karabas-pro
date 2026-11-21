#pragma once
#include <stdbool.h>
#include <stdint.h>
typedef struct { uint32_t bit_rate; uint8_t stop_bits, parity, data_bits; } cdc_line_coding_t;
uint32_t tud_cdc_n_available(uint8_t itf);
int32_t tud_cdc_n_read_char(uint8_t itf);
uint32_t tud_cdc_n_write_char(uint8_t itf, char c);
uint32_t tud_cdc_n_write_flush(uint8_t itf);
bool tud_cdc_n_connected(uint8_t itf);
void tud_cdc_n_get_line_coding(uint8_t itf, cdc_line_coding_t *lc);
