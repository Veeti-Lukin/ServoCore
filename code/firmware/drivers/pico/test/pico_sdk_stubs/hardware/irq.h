#pragma once

// HOST TEST STUB
#include <cstdint>
#define NUM_IRQS    52u
#define USBCTRL_IRQ 14
void irq_set_enabled(unsigned num, bool enabled);
bool irq_is_enabled(unsigned num);
