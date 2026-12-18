#ifndef FIRMWARE_DRIVERS_PICO_INTERRUPTGUARD_H
#define FIRMWARE_DRIVERS_PICO_INTERRUPTGUARD_H

#include <cstdint>
#include <initializer_list>

namespace drivers {

/**
 * @brief Masks one or more specific interrupts for its lifetime (RAII).
 *
 * Use it around code in the main loop that touches state shared with an interrupt handler, so the handler cannot
 * run halfway through:
 * @code
 *   {
 *       drivers::InterruptGuard guard(USBCTRL_IRQ);
 *       ring_buffer.push(byte);
 *   }   // USBCTRL_IRQ enabled again here
 * @endcode
 *
 * Only the interrupts that were enabled when the guard was made are enabled again when it is destroyed, so guards
 * nest: an inner guard for an interrupt that an outer guard already masked leaves it masked.
 *
 * The interrupt enables are per core: this masks the interrupts on the calling core only.
 */
class InterruptGuard {
public:
    /** @param irq_number NVIC interrupt number, e.g. USBCTRL_IRQ or a driver's getIrqNumber(). */
    explicit InterruptGuard(unsigned int irq_number);
    /** @param irq_numbers NVIC interrupt numbers, e.g. {UART0_IRQ, TIMER_IRQ_3}. */
    InterruptGuard(std::initializer_list<unsigned int> irq_numbers);
    ~InterruptGuard();

    InterruptGuard(const InterruptGuard&)            = delete;
    InterruptGuard& operator=(const InterruptGuard&) = delete;

private:
    /// Disables the interrupt and remembers it in disabled_irqs_. Does nothing if it was already disabled.
    void disableIrq(unsigned int irq_number);

    /// Bit n set: interrupt n was enabled and this guard disabled it.
    uint64_t disabled_irqs_ = 0;
};

/**
 * @brief Disables all interrupts for its lifetime (RAII).
 *
 * For short sections that must not be interrupted by anything. Prefer InterruptGuard when only one or a few
 * handlers share the state, so unrelated interrupts keep running.
 *
 * Restores the previous state when destroyed, so guards nest. Affects the calling core only: code on the other
 * core keeps running.
 */
class GlobalInterruptGuard {
public:
    GlobalInterruptGuard();
    ~GlobalInterruptGuard();

    GlobalInterruptGuard(const GlobalInterruptGuard&)            = delete;
    GlobalInterruptGuard& operator=(const GlobalInterruptGuard&) = delete;

private:
    /// Whether interrupts were on when the guard was made. If not, e.g. in a nested guard, they are left off.
    bool were_enabled_;
};

}  // namespace drivers

#endif  // FIRMWARE_DRIVERS_PICO_INTERRUPTGUARD_H
