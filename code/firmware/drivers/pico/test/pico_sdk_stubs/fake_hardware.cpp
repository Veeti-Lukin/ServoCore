// HOST TEST STUB: backing storage and behaviour for the simulated peripherals.
#include "fake_hardware.h"

#include <cstring>

#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/resets.h"
#include "hardware/structs/usb.h"
#include "hardware/structs/usb_dpram.h"
#include "hardware/sync.h"
#include "pico/platform.h"
#include "pico/time.h"
#include "pico/unique_id.h"

namespace {

usb_hw_t           g_usb_hw;      // the real register block
usb_hw_t           g_usb_hw_set;  // "set" alias window
usb_hw_t           g_usb_hw_clr;  // "clear" alias window
usb_device_dpram_t g_dpram;

bool     g_irq_enabled       = false;
int      g_gpio_function[64] = {};
uint32_t g_clock_us          = 0;

}  // namespace

usb_hw_t* const           usb_hw    = &g_usb_hw;
usb_device_dpram_t* const usb_dpram = &g_dpram;

// ---- address_mapped.h / alias windows ----
void* hw_set_alias_untyped(volatile void* addr) {
    return (addr == static_cast<volatile void*>(&g_usb_hw)) ? static_cast<void*>(&g_usb_hw_set) : nullptr;
}
void* hw_clear_alias_untyped(volatile void* addr) {
    return (addr == static_cast<volatile void*>(&g_usb_hw)) ? static_cast<void*>(&g_usb_hw_clr) : nullptr;
}
usb_stub_reg& usb_stub_reg::operator=(uint32_t v) {
    const char* self   = reinterpret_cast<const char*>(this);
    auto        inside = [self](const usb_hw_t& block) {
        const char* base = reinterpret_cast<const char*>(&block);
        return self >= base && self < base + sizeof(usb_hw_t);
    };
    if (inside(g_usb_hw_set)) {
        auto* target = reinterpret_cast<usb_stub_reg*>(reinterpret_cast<char*>(&g_usb_hw) +
                                                       (self - reinterpret_cast<const char*>(&g_usb_hw_set)));
        target->value |= v;
    } else if (inside(g_usb_hw_clr)) {
        auto* target = reinterpret_cast<usb_stub_reg*>(reinterpret_cast<char*>(&g_usb_hw) +
                                                       (self - reinterpret_cast<const char*>(&g_usb_hw_clr)));
        target->value &= ~v;
    } else {
        value = v;
    }
    return *this;
}

void hw_set_bits(usb_stub_reg* reg, uint32_t mask) {
    reg->value |= mask;
    if (reg == &g_usb_hw.abort) {
        if (fake_hardware::on_abort) fake_hardware::on_abort();
        if (fake_hardware::abort_finishes) g_usb_hw.abort_done.value |= mask;
    }
}
void hw_clear_bits(usb_stub_reg* reg, uint32_t mask) { reg->value &= ~mask; }

// ---- irq.h ----
void irq_set_enabled(unsigned, bool enabled) {
    g_irq_enabled = enabled;
    if (enabled && fake_hardware::on_interrupt_enabled) fake_hardware::on_interrupt_enabled();
}
bool irq_is_enabled(unsigned) { return g_irq_enabled; }

// ---- sync.h ----
uint32_t save_and_disable_interrupts() { return 0; }
void     enable_interrupts() {}

// ---- resets.h ----
void reset_block_mask(uint32_t) {}
void unreset_block_mask_wait_blocking(uint32_t) {}

// ---- gpio.h ----
void gpio_set_function(uint gpio, gpio_function_t fn) { g_gpio_function[gpio] = fn; }
void gpio_pull_down(uint) {}

// ---- platform.h ----
void    busy_wait_at_least_cycles(uint32_t) {}
uint8_t rp2040_chip_version() { return 2; }

// ---- unique_id.h ----
void pico_get_unique_board_id_string(char* id_out, uint len) {
    static const char K_ID[] = "E66138528B123456";
    strncpy(id_out, K_ID, len);
    if (len) id_out[len - 1] = '\0';
}

// ---- time.h ----
uint32_t time_us_32(void) { return g_clock_us++; }

// ---- controls ----
namespace fake_hardware {

std::function<void()> on_interrupt_enabled;
std::function<void()> on_abort;
bool                  abort_finishes = true;

void reset() {
    memset(&g_usb_hw, 0, sizeof(g_usb_hw));
    memset(&g_dpram, 0, sizeof(g_dpram));
    on_interrupt_enabled = nullptr;
    on_abort             = nullptr;
    abort_finishes       = true;
    g_irq_enabled        = false;
    for (int& f : g_gpio_function) f = -1;
    g_clock_us = 0;
}

int  gpioFunction(unsigned pin) { return g_gpio_function[pin]; }
void advanceClockUs(uint32_t us) { g_clock_us += us; }

}  // namespace fake_hardware
