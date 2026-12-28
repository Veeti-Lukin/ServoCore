#ifndef HARDWARE_ADDRESS_MAPPED_H
#define HARDWARE_ADDRESS_MAPPED_H
// HOST TEST STUB
#include <cstdint>
typedef volatile uint32_t io_rw_32;

void hw_set_bits(io_rw_32* reg, uint32_t mask);
void hw_clear_bits(io_rw_32* reg, uint32_t mask);
#endif
