#pragma once
#include <stdbool.h>
#include <stdint.h>
#define GPIO_OUT 1
#define GPIO_IN 0
void gpio_init(unsigned pin);
void gpio_put(unsigned pin, bool v);
bool gpio_get(unsigned pin);
void gpio_set_dir(unsigned pin, bool out);
void gpio_pull_up(unsigned pin);
