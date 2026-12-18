#ifndef HW_MAPPINGS_H
#define HW_MAPPINGS_H

#include <drivers/TimerDriver.h>
#include <drivers/usb/UsbDevice.h>
#include <hardware/timer.h>
#include <hardware/uart.h>

#include <cstddef>

namespace hw_mappings {

const auto     K_SERIAL_COMMUNICATION_UART_INSTANCE = uart0;
constexpr auto K_SERIAL_COMMUNICATION_UART_TX_PIN   = 0;
constexpr auto K_SERIAL_COMMUNICATION_UART_RX_PIN   = 1;

const auto     K_DEBUG_UART_INSTANCE                = uart1;  // Cant be constexpr
constexpr auto K_DEBUG_UART_TX_PIN                  = 4;
constexpr auto K_DEBUG_UART_RX_PIN                  = 5;

constexpr unsigned int K_STATUS_LED_RED_PIN         = 15;
constexpr unsigned int K_STATUS_LED_GREEN_PIN       = 9;
constexpr unsigned int K_STATUS_LED_BLUE_PIN        = 13;

const auto     K_PERIODIC_LED_TIMER_INSTANCE        = timer_hw;
constexpr auto K_PERIODIC_LED_TIMER_ALARM_CHANNEL   = drivers::TimerAlarmChannel::alarm3;

// ---------------------------------- USB ----------------------------------
// The USB serial ports this board presents, in interface order (port i uses interfaces 2i and 2i+1).
enum UsbPort : uint8_t { K_USB_PORT_PROTOCOL = 0, K_USB_PORT_DEBUG = 1, K_USB_PORT_COUNT };

// TODO: TEMPORARY identity. This is the Pico SDK's own CDC VID/PID so every host already knows the device while
// the real ones are pending. Replace with ServoCore's VID/PID before anything leaves the bench.
constexpr drivers::usb::DeviceConfig K_USB_CONFIG{
    .vendor_id                = 0x2E8A,
    .product_id               = 0x000A,
    .pretty_manufacturer_name = "Veeti Lukin",
    .pretty_product_name      = "ServoCore",
    .pretty_port_names        = {"ServoCore Protocol", "ServoCore Debug"},  // in UsbPort order
    .self_powered             = true,  // MCU runs from the motor supply through the buck, not from VBUS
    .max_power_ma             = 100,
};
static_assert(drivers::usb::isValidConfig(K_USB_CONFIG));

// GPIO wired to the USB-C VBUS divider, or -1 when the board has none. The Pico W routes VBUS sense to its
// wireless chip, so there is nothing to read on the dev board. The ServoCore board is self-powered and needs one:
// it must be one of GPIO 1, 4, 7, ... 28, the pins the USB controller can read itself.
constexpr int K_USB_VBUS_DETECT_PIN = -1;
static_assert(drivers::usb::isValidVbusDetectPin(K_USB_VBUS_DETECT_PIN));

}  // namespace hw_mappings

#endif  // HW_MAPPINGS_H
