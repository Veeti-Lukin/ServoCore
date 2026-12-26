#ifndef HARDWARE_SYNC_H
#define HARDWARE_SYNC_H
// HOST TEST STUB: only here so InterruptGuard.cpp links. The USB driver does not use GlobalInterruptGuard.
#include <cstdint>
uint32_t save_and_disable_interrupts();
void     enable_interrupts();
#endif
