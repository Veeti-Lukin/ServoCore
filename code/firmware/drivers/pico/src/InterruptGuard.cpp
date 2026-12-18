#include "drivers/InterruptGuard.h"

#include <hardware/irq.h>  // PICO SDK

#include <climits>

#include "assert/assert.h"

namespace drivers {

namespace {

/// Number of interrupts on the chip. NUM_IRQS comes from the Pico SDK: 32 on RP2040, 52 on RP2350.
constexpr unsigned int K_AMOUNT_OF_INTERRUPTS = NUM_IRQS;

}  // namespace

/// ------------------------------ InterruptGuard ------------------------------

InterruptGuard::InterruptGuard(unsigned int irq_number) { disableIrq(irq_number); }

InterruptGuard::InterruptGuard(std::initializer_list<unsigned int> irq_numbers) {
    for (unsigned int irq_number : irq_numbers) {
        disableIrq(irq_number);
    }
}

InterruptGuard::~InterruptGuard() {
    const auto isBitSet = [](uint64_t bits, unsigned int bit_index) {
        return (bits & (uint64_t{1} << bit_index)) != 0;
    };

    for (unsigned int irq_number = 0; irq_number < K_AMOUNT_OF_INTERRUPTS; irq_number++) {
        if (isBitSet(disabled_irqs_, irq_number)) {
            irq_set_enabled(irq_number, true);
        }
    }
}

void InterruptGuard::disableIrq(unsigned int irq_number) {
    static_assert(K_AMOUNT_OF_INTERRUPTS <= sizeof(disabled_irqs_) * CHAR_BIT,
                  "disabled_irqs_ needs a bit for every interrupt");
    ASSERT_WITH_MESSAGE(irq_number < K_AMOUNT_OF_INTERRUPTS, "Interrupt number out of range");

    const auto setBit = [](uint64_t& bits, unsigned int bit_index) { bits |= uint64_t{1} << bit_index; };

    if (irq_is_enabled(irq_number)) {
        irq_set_enabled(irq_number, false);
        setBit(disabled_irqs_, irq_number);
    }
}

}  // namespace drivers
