#ifndef FAKEHARDWARE_H
#define FAKEHARDWARE_H
// HOST TEST STUB: state and controls for the simulated RP2 USB controller, GPIO and clock.
#include <cstdint>
#include <functional>

namespace fake_hardware {

void reset();                                 // zero all fake peripherals
int  gpioFunction(unsigned pin);              // last gpio_set_function() value, -1 if never set
void advanceClockUs(uint32_t us);             // time_us_32() also moves 1 us per call, so bounded waits end

/// Called whenever the driver enables its interrupt again: the moment a waiting interrupt would run.
extern std::function<void()> on_interrupt_enabled;
/// Called when the driver aborts an endpoint, before the controller says it is done: the last moment for a packet.
extern std::function<void()> on_abort;
/// Whether the controller ever says that an abort is done.
extern bool abort_finishes;

}  // namespace fake_hardware

#endif
