#pragma once
#include <stdint.h>

#define GPIO_PIN_CNF_PULL_Pullup 3
void gpio_input(uint32_t pin, uint32_t pull);
void gpio_output(uint32_t pin, bool initial);
void gpio_disconnect(uint32_t pin);
bool gpio_read(uint32_t pin);
