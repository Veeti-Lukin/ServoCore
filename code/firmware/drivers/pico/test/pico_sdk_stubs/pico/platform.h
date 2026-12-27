#pragma once

// HOST TEST STUB: there is nothing to wait for.
#include <cstdint>
void    busy_wait_at_least_cycles(uint32_t minimum_cycles);
uint8_t rp2040_chip_version(void);
