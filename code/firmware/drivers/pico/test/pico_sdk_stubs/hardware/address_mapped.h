#pragma once

// HOST TEST STUB
#include <cstdint>
typedef volatile uint32_t io_rw_32;

void hw_set_bits(io_rw_32* reg, uint32_t mask);
void hw_clear_bits(io_rw_32* reg, uint32_t mask);
