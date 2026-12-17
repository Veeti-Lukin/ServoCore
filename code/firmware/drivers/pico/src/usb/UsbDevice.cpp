#include "drivers/usb/UsbDevice.h"

#include <hardware/address_mapped.h>
#include <hardware/gpio.h>
#include <hardware/regs/usb.h>
#include <hardware/resets.h>
#include <hardware/structs/usb.h>
#include <hardware/structs/usb_dpram.h>
#include <pico/bootrom.h>
#include <pico/unique_id.h>

#include <cstring>

#include "assert/assert.h"

namespace drivers::usb {

namespace {

// Atomic set / clear aliases of the controller register block. The SDK does not define these for USB; its own
// low-level example defines them the same way.
#define USB_HW_SET   (reinterpret_cast<usb_hw_t*>(hw_set_alias_untyped(usb_hw)))
#define USB_HW_CLEAR (reinterpret_cast<usb_hw_t*>(hw_clear_alias_untyped(usb_hw)))

// Endpoint-control register fields (DPRAM ep_ctrl).
constexpr uint32_t K_EP_CTRL_ENABLE         = EP_CTRL_ENABLE_BITS;
constexpr uint32_t K_EP_CTRL_INT_PER_BUFFER = EP_CTRL_INTERRUPT_PER_BUFFER;
constexpr uint32_t K_EP_CTRL_TYPE_LSB       = EP_CTRL_BUFFER_TYPE_LSB;

// Buffer-status bits: IN of endpoint n is bit 2n, OUT of endpoint n is bit 2n+1.
constexpr uint32_t bufferStatusBit(uint8_t endpoint_number, bool is_in) {
    return 1u << (endpoint_number * 2 + (is_in ? 0 : 1));
}

constexpr uint32_t K_EP0_IN_STATUS_BIT  = bufferStatusBit(0, true);
constexpr uint32_t K_EP0_OUT_STATUS_BIT = bufferStatusBit(0, false);

uint8_t* dpramBase() { return reinterpret_cast<uint8_t*>(usb_dpram); }

}  // namespace

/// ------------------------------ Construction / lifecycle ------------------------------

UsbDevice::UsbDevice(const DeviceConfig& config, const Strings& strings, std::span<UsbCdcPort> ports,
                     int vbus_detect_pin)
    : config_(config),
      ports_(ports),
      vbus_detect_pin_(vbus_detect_pin),
      vbus_sense_(vbusSenseModeForPin(vbus_detect_pin)) {
    ASSERT_WITH_MESSAGE(!ports_.empty() && ports_.size() <= K_MAX_CDC_PORTS, "UsbDevice supports 1..4 CDC ports");
    ASSERT_WITH_MESSAGE(isValidConfig(config_), "USB power configuration cannot be described to a host");

    device_descriptor_               = makeDeviceDescriptor(config_);
    configuration_descriptor_length_ = writeConfigurationDescriptor(config_, ports_.size(), configuration_descriptor_);

    strings_[K_STRING_INDEX_MANUFACTURER] = strings.manufacturer;
    strings_[K_STRING_INDEX_PRODUCT]      = strings.product;
    strings_[K_STRING_INDEX_SERIAL]       = strings.serial;
    for (size_t i = 0; i < ports_.size(); i++) {
        strings_[portNameString(i)] = strings.port_names[i];
        ports_[i].attach(*this);
    }
}

UsbDevice::VbusSense UsbDevice::vbusSenseModeForPin(int pin) {
    if (pin < 0) {
        return VbusSense::none;
    }
    // The controller's VBUS_DETECT input is selectable on every third GPIO (see IO_BANK0 FUNCSEL tables).
    return (pin % 3 == 1) ? VbusSense::controller_pin : VbusSense::polled_gpio;
}

void UsbDevice::init() {
    // Serial number from the chip's unique ID unless the application supplied one.
    if (strings_[K_STRING_INDEX_SERIAL] == nullptr) {
        pico_get_unique_board_id_string(unique_serial_, sizeof(unique_serial_));
        strings_[K_STRING_INDEX_SERIAL] = unique_serial_;
    }

    configureVbusSense();
    resetController();
    programEndpoints();

    switch (vbus_sense_) {
        case VbusSense::none:
            // Nothing to sense: connect unconditionally.
            stats_.vbus_present = true;
            connect();
            break;
        case VbusSense::controller_pin:
            // The pull-up is requested now and the controller applies it only while its VBUS_DETECT input is high.
            stats_.vbus_present = (usb_hw->sie_status & USB_SIE_STATUS_VBUS_DETECTED_BITS) != 0;
            connect();
            break;
        case VbusSense::polled_gpio:
            stats_.vbus_present = gpio_get(static_cast<uint>(vbus_detect_pin_));
            if (stats_.vbus_present) {
                connect();
            }
            break;
    }
}

void UsbDevice::deInit() {
    disconnect();
    irq_set_enabled(K_NVIC_INTERRUPT_NUMBER, false);
    reset_block_mask(RESETS_RESET_USBCTRL_BITS);
}

void UsbDevice::run() {
    switch (vbus_sense_) {
        case VbusSense::none:
            return;
        case VbusSense::controller_pin:
            // Status only: the controller has already applied or released the pull-up itself.
            onVbusChanged((usb_hw->sie_status & USB_SIE_STATUS_VBUS_DETECTED_BITS) != 0);
            return;
        case VbusSense::polled_gpio:
            onVbusChanged(gpio_get(static_cast<uint>(vbus_detect_pin_)));
            return;
    }
}

void UsbDevice::onVbusChanged(bool present) {
    if (present == stats_.vbus_present) {
        return;
    }
    stats_.vbus_present = present;
    if (vbus_sense_ == VbusSense::polled_gpio) {
        if (present) {
            connect();
        } else {
            disconnect();
        }
    } else if (!present) {
        // Cable pulled: the controller dropped the pull-up; drop the address and the session on our side too.
        usb_hw->dev_addr_ctrl = 0;
        resetTransferState();
    }
}

/// ------------------------------ Hardware ------------------------------

void UsbDevice::resetController() {
    reset_block_mask(RESETS_RESET_USBCTRL_BITS);
    unreset_block_mask_wait_blocking(RESETS_RESET_USBCTRL_BITS);

    memset(dpramBase(), 0, K_DPRAM_SIZE);

    // Route the controller to the on-chip PHY, under software connect control.
    usb_hw->muxing = USB_USB_MUXING_TO_PHY_BITS | USB_USB_MUXING_SOFTCON_BITS;
    // VBUS detect: from the muxed pin when the board has one the controller can read; otherwise forced on, and in
    // the polled mode the pull-up is gated by run() instead.
    if (vbus_sense_ == VbusSense::controller_pin) {
        usb_hw->pwr = 0;
    } else {
        usb_hw->pwr = USB_USB_PWR_VBUS_DETECT_BITS | USB_USB_PWR_VBUS_DETECT_OVERRIDE_EN_BITS;
    }
    // Device mode.
    usb_hw->main_ctrl = USB_MAIN_CTRL_CONTROLLER_EN_BITS;
    // One interrupt per endpoint-0 buffer; the pull-up is left off until connect().
    usb_hw->sie_ctrl  = USB_SIE_CTRL_EP0_INT_1BUF_BITS;
    usb_hw->inte      = USB_INTS_BUFF_STATUS_BITS | USB_INTS_BUS_RESET_BITS | USB_INTS_SETUP_REQ_BITS |
                        USB_INTS_DEV_SUSPEND_BITS | USB_INTS_DEV_RESUME_FROM_HOST_BITS;

    resetTransferState();
}

void UsbDevice::configureVbusSense() {
    switch (vbus_sense_) {
        case VbusSense::none:
            break;
        case VbusSense::controller_pin:
            // Hand the pin to the USB controller; keep a pull-down so an unpopulated divider reads "no VBUS".
            gpio_set_function(static_cast<uint>(vbus_detect_pin_), GPIO_FUNC_USB);
            gpio_pull_down(static_cast<uint>(vbus_detect_pin_));
            break;
        case VbusSense::polled_gpio:
            gpio_init(static_cast<uint>(vbus_detect_pin_));
            gpio_set_dir(static_cast<uint>(vbus_detect_pin_), false);
            gpio_pull_down(static_cast<uint>(vbus_detect_pin_));
            break;
    }
}

// Each port has three endpoints, numbered and placed by usb_descriptors.h. The notification endpoint is described
// to the host and enabled, but never sent on, so it has no runtime state.
void UsbDevice::programEndpoints() {
    const auto endpointControl = [](uint8_t transfer_type, uint16_t dpram_offset) {
        return K_EP_CTRL_ENABLE | K_EP_CTRL_INT_PER_BUFFER |
               (static_cast<uint32_t>(transfer_type) << K_EP_CTRL_TYPE_LSB) | dpram_offset;
    };

    for (size_t i = 0; i < ports_.size(); i++) {
        UsbCdcPort&   port         = ports_[i];
        const uint8_t notification = notificationEndpoint(i);
        const uint8_t data         = dataEndpoint(i);

        usb_dpram->ep_ctrl[notification - 1].in =
            endpointControl(K_TRANSFER_TYPE_INTERRUPT, bufferOffset(i, PortBuffer::notification));
        usb_dpram->ep_ctrl[data - 1].out = endpointControl(K_TRANSFER_TYPE_BULK, bufferOffset(i, PortBuffer::data_out));
        usb_dpram->ep_ctrl[data - 1].in  = endpointControl(K_TRANSFER_TYPE_BULK, bufferOffset(i, PortBuffer::data_in));

        port.data_out_ = Endpoint{.buffer_control = &usb_dpram->ep_buf_ctrl[data].out,
                                  .buffer         = dpramBase() + bufferOffset(i, PortBuffer::data_out)};
        port.data_in_  = Endpoint{.buffer_control = &usb_dpram->ep_buf_ctrl[data].in,
                                  .buffer         = dpramBase() + bufferOffset(i, PortBuffer::data_in)};
    }
}

void UsbDevice::connect() {
    if (pullup_enabled_) {
        return;
    }
    pullup_enabled_      = true;
    USB_HW_SET->sie_ctrl = USB_SIE_CTRL_PULLUP_EN_BITS;
}

void UsbDevice::disconnect() {
    if (pullup_enabled_) {
        USB_HW_CLEAR->sie_ctrl = USB_SIE_CTRL_PULLUP_EN_BITS;
        pullup_enabled_        = false;
    }
    usb_hw->dev_addr_ctrl = 0;
    resetTransferState();
}

// The controller can pick up a buffer the moment AVAIL is set, so the length and flags are written first and
// AVAIL is set in a second write after a short delay (this is the sequence the SDK's low-level example uses).
void UsbDevice::writeBufferControl(volatile uint32_t* buffer_control, uint32_t value) {
    *buffer_control = value & ~USB_BUF_CTRL_AVAIL;
    __asm volatile("nop\nnop\nnop");
    *buffer_control = value;
}

/// ------------------------------ Services for the ports ------------------------------

UsbDevice::InterruptGuard::InterruptGuard() : was_enabled_(irq_is_enabled(K_NVIC_INTERRUPT_NUMBER)) {
    if (was_enabled_) {
        irq_set_enabled(K_NVIC_INTERRUPT_NUMBER, false);
    }
}

UsbDevice::InterruptGuard::~InterruptGuard() {
    if (was_enabled_) {
        irq_set_enabled(K_NVIC_INTERRUPT_NUMBER, true);
    }
}

void UsbDevice::armOut(Endpoint& endpoint) {
    uint32_t value = K_FULL_SPEED_MAX_PACKET_SIZE | USB_BUF_CTRL_AVAIL;
    if (endpoint.next_packet_is_data1) {
        value |= USB_BUF_CTRL_DATA1_PID;
    }
    endpoint.next_packet_is_data1 = !endpoint.next_packet_is_data1;
    endpoint.busy                 = true;
    writeBufferControl(endpoint.buffer_control, value);
}

void UsbDevice::startIn(Endpoint& endpoint, std::span<const uint8_t> data) {
    ASSERT_WITH_MESSAGE(data.size() <= K_FULL_SPEED_MAX_PACKET_SIZE, "IN packet larger than max packet size");
    if (!data.empty()) {
        memcpy(endpoint.buffer, data.data(), data.size());
    }
    uint32_t value = static_cast<uint32_t>(data.size()) | USB_BUF_CTRL_FULL | USB_BUF_CTRL_AVAIL;
    if (endpoint.next_packet_is_data1) {
        value |= USB_BUF_CTRL_DATA1_PID;
    }
    endpoint.next_packet_is_data1 = !endpoint.next_packet_is_data1;
    endpoint.busy                 = true;
    writeBufferControl(endpoint.buffer_control, value);
}

void UsbDevice::rebootToBootloader() { reset_usb_boot(0, 0); }

/// ------------------------------ Interrupt handling ------------------------------

void UsbDevice::handleInterrupt() {
    const uint32_t status = usb_hw->ints;

    if (status & USB_INTS_BUS_RESET_BITS) {
        USB_HW_CLEAR->sie_status = USB_SIE_STATUS_BUS_RESET_BITS;
        onBusReset();
    }

    if (status & USB_INTS_DEV_SUSPEND_BITS) {
        USB_HW_CLEAR->sie_status = USB_SIE_STATUS_SUSPENDED_BITS;
        stats_.suspended         = true;
    }

    if (status & USB_INTS_DEV_RESUME_FROM_HOST_BITS) {
        USB_HW_CLEAR->sie_status = USB_SIE_STATUS_RESUME_BITS;
        stats_.suspended         = false;
    }

    if (status & USB_INTS_SETUP_REQ_BITS) {
        USB_HW_CLEAR->sie_status = USB_SIE_STATUS_SETUP_REC_BITS;
        stats_.suspended         = false;  // any bus traffic means the host is awake
        handleSetupPacket();
    }

    if (status & USB_INTS_BUFF_STATUS_BITS) {
        const uint32_t buffer_status = usb_hw->buf_status;

        if (buffer_status & K_EP0_IN_STATUS_BIT) {
            USB_HW_CLEAR->buf_status = K_EP0_IN_STATUS_BIT;
            onControlInComplete();
        }
        if (buffer_status & K_EP0_OUT_STATUS_BIT) {
            const uint16_t length    = usb_dpram->ep_buf_ctrl[0].out & USB_BUF_CTRL_LEN_MASK;
            USB_HW_CLEAR->buf_status = K_EP0_OUT_STATUS_BIT;
            onControlOutComplete(length);
        }

        handleDataEndpoints(buffer_status);
    }
}

// Only the data endpoints complete transfers: the notification endpoints are never armed.
void UsbDevice::handleDataEndpoints(uint32_t buffer_status) {
    for (size_t i = 0; i < ports_.size(); i++) {
        UsbCdcPort&    port    = ports_[i];
        const uint8_t  number  = dataEndpoint(i);
        const uint32_t in_bit  = bufferStatusBit(number, true);
        const uint32_t out_bit = bufferStatusBit(number, false);

        if (buffer_status & in_bit) {
            USB_HW_CLEAR->buf_status = in_bit;
            port.data_in_.busy       = false;
            port.onDataInComplete();
        }
        if (buffer_status & out_bit) {
            USB_HW_CLEAR->buf_status = out_bit;
            const uint16_t length    = *port.data_out_.buffer_control & USB_BUF_CTRL_LEN_MASK;
            port.data_out_.busy      = false;
            port.onDataOutComplete(length);
        }
    }
}

void UsbDevice::onBusReset() {
    stats_.bus_resets++;
    usb_hw->dev_addr_ctrl = 0;
    resetTransferState();
}

void UsbDevice::resetTransferState() {
    const bool was_configured     = stats_.configured;
    stats_.configured             = false;
    stats_.suspended              = false;
    address_pending_              = false;
    control_stage_                = ControlStage::idle;
    // Drop anything in flight: the controller does not clear buffer controls on a bus reset by itself, and a
    // packet armed for the old session must never be delivered to the new one.
    usb_dpram->ep_buf_ctrl[0].in  = 0;
    usb_dpram->ep_buf_ctrl[0].out = 0;
    for (UsbCdcPort& port : ports_) {
        for (Endpoint* endpoint : {&port.data_out_, &port.data_in_}) {
            endpoint->busy                 = false;
            endpoint->next_packet_is_data1 = false;
            if (endpoint->buffer_control != nullptr) {
                *endpoint->buffer_control = 0;
            }
        }
        if (was_configured) {
            port.onDisconnected();
        }
    }
}

UsbCdcPort* UsbDevice::portForInterface(uint16_t setup_index) {
    const uint8_t port = portOfInterface(static_cast<uint8_t>(setup_index & 0xFF));
    return port < ports_.size() ? &ports_[port] : nullptr;
}

/// ------------------------------ Endpoint 0: control transfers ------------------------------

void UsbDevice::handleSetupPacket() {
    stats_.setup_packets++;
    memcpy(&current_setup_, const_cast<const uint8_t*>(usb_dpram->setup_packet), sizeof(current_setup_));

    // Every control transfer starts its data and status stages with DATA1.
    control_in_data1_  = true;
    control_out_data1_ = true;
    control_stage_     = ControlStage::idle;

    switch (current_setup_.request_type & K_REQUEST_TYPE_MASK) {
        case K_REQUEST_TYPE_STANDARD:
            handleStandardRequest(current_setup_);
            break;
        case K_REQUEST_TYPE_CLASS:
            handleClassRequest(current_setup_);
            break;
        default:
            stallControl();
            break;
    }
}

void UsbDevice::handleStandardRequest(const SetupPacket& setup) {
    switch (setup.request) {
        case K_REQUEST_SET_ADDRESS:
            // The new address takes effect only after the status stage has been acknowledged.
            pending_address_ = static_cast<uint8_t>(setup.value & 0x7F);
            address_pending_ = true;
            sendControlStatus();
            break;

        case K_REQUEST_SET_CONFIGURATION:
            stats_.configured = (setup.value != 0);
            if (stats_.configured) {
                for (UsbCdcPort& port : ports_) {
                    port.onConfigured();
                }
            }
            sendControlStatus();
            break;

        case K_REQUEST_GET_CONFIGURATION:
            control_scratch_[0] = stats_.configured ? 1 : 0;
            sendControlData(std::span<const uint8_t>(control_scratch_, 1), setup.length);
            break;

        case K_REQUEST_GET_DESCRIPTOR:
            handleGetDescriptor(setup);
            break;

        case K_REQUEST_GET_STATUS:
            control_scratch_[0] = config_.self_powered ? 1 : 0;
            control_scratch_[1] = 0;
            sendControlData(std::span<const uint8_t>(control_scratch_, 2), setup.length);
            break;

        case K_REQUEST_GET_INTERFACE:
            control_scratch_[0] = 0;  // only alternate setting 0 exists
            sendControlData(std::span<const uint8_t>(control_scratch_, 1), setup.length);
            break;

        case K_REQUEST_SET_INTERFACE:
        case K_REQUEST_CLEAR_FEATURE:
        case K_REQUEST_SET_FEATURE:
            sendControlStatus();  // accepted; no alternate settings or features are managed
            break;

        default:
            stallControl();
            break;
    }
}

void UsbDevice::handleGetDescriptor(const SetupPacket& setup) {
    const uint8_t type  = static_cast<uint8_t>(setup.value >> 8);
    const uint8_t index = static_cast<uint8_t>(setup.value & 0xFF);

    switch (type) {
        case K_DESCRIPTOR_TYPE_DEVICE:
            sendControlData(getDeviceDescriptor(), setup.length);
            break;

        case K_DESCRIPTOR_TYPE_CONFIGURATION:
            sendControlData(getConfigurationDescriptor(), setup.length);
            break;

        case K_DESCRIPTOR_TYPE_STRING: {
            const uint16_t length = buildStringDescriptor(index, control_scratch_);
            if (length == 0) {
                stallControl();
            } else {
                sendControlData(std::span<const uint8_t>(control_scratch_, length), setup.length);
            }
            break;
        }

        default:
            // Device qualifier and anything else: a full-speed-only device stalls these.
            stallControl();
            break;
    }
}

// Builds string descriptor `index` into `out` as UTF-16LE from the ASCII table. Returns 0 if no such string.
uint16_t UsbDevice::buildStringDescriptor(uint8_t index, std::span<uint8_t> out) {
    if (index == 0) {
        out[0] = 4;
        out[1] = K_DESCRIPTOR_TYPE_STRING;
        out[2] = static_cast<uint8_t>(K_LANGUAGE_ID_ENGLISH_US & 0xFF);
        out[3] = static_cast<uint8_t>(K_LANGUAGE_ID_ENGLISH_US >> 8);
        return 4;
    }
    if (index >= strings_.size() || strings_[index] == nullptr) {
        return 0;
    }
    const char*  text      = strings_[index];
    const size_t max_chars = (out.size() - 2) / 2;
    size_t       count     = 0;
    while (text[count] != '\0' && count < max_chars) {
        out[2 + count * 2]     = static_cast<uint8_t>(text[count]);
        out[2 + count * 2 + 1] = 0;
        count++;
    }
    out[0] = static_cast<uint8_t>(2 + count * 2);
    out[1] = K_DESCRIPTOR_TYPE_STRING;
    return out[0];
}

void UsbDevice::handleClassRequest(const SetupPacket& setup) {
    UsbCdcPort* port = portForInterface(setup.index);
    if (port == nullptr) {
        stallControl();
        return;
    }

    if (setup.request_type & K_REQUEST_DIRECTION_IN) {
        const int written = port->onControlIn(setup, control_scratch_);
        if (written < 0) {
            stallControl();
            return;
        }
        sendControlData(std::span<const uint8_t>(control_scratch_, static_cast<size_t>(written)), setup.length);
    } else if (setup.length == 0) {
        if (port->onControlOut(setup, {})) {
            sendControlStatus();
        } else {
            stallControl();
        }
    } else {
        // The host will send one data packet; deliver it on completion, then acknowledge.
        control_stage_ = ControlStage::data_out;
        armControlOut(setup.length > K_FULL_SPEED_MAX_PACKET_SIZE ? K_FULL_SPEED_MAX_PACKET_SIZE : setup.length);
    }
}

// Starts a device-to-host data stage. `data` must stay valid until the transfer completes (descriptors are
// constexpr tables; short replies are staged in control_scratch_).
void UsbDevice::sendControlData(std::span<const uint8_t> data, uint16_t requested_length) {
    if (requested_length == 0) {
        // No data stage was requested: the transfer ends with a device-to-host zero-length status packet.
        sendControlStatus();
        return;
    }
    uint16_t length = static_cast<uint16_t>(data.size());
    if (length > requested_length) {
        length = requested_length;  // never send more than the host asked for
    }
    control_in_pointer_   = data.data();
    control_in_remaining_ = length;
    // If we send less than requested and the last packet is full-sized, a zero-length packet must follow so the
    // host knows the data stage is over.
    control_in_needs_zlp_ =
        (length < requested_length) && (length % K_FULL_SPEED_MAX_PACKET_SIZE == 0) && (length != 0);
    control_stage_ = ControlStage::data_in;
    pumpControlIn();
}

void UsbDevice::pumpControlIn() {
    uint16_t chunk = control_in_remaining_;
    if (chunk > K_FULL_SPEED_MAX_PACKET_SIZE) {
        chunk = K_FULL_SPEED_MAX_PACKET_SIZE;
    }

    if (chunk == 0 && !control_in_needs_zlp_) {
        // Data stage done: the host acknowledges with a zero-length OUT packet.
        control_stage_ = ControlStage::status_out;
        armControlOut(0);
        return;
    }

    if (chunk > 0) {
        memcpy(usb_dpram->ep0_buf_a, control_in_pointer_, chunk);
    }
    control_in_pointer_ += chunk;
    control_in_remaining_ = static_cast<uint16_t>(control_in_remaining_ - chunk);
    if (chunk < K_FULL_SPEED_MAX_PACKET_SIZE) {
        control_in_needs_zlp_ = false;  // this (short or zero-length) packet terminates the stage
    }

    uint32_t value = chunk | USB_BUF_CTRL_FULL | USB_BUF_CTRL_AVAIL;
    if (control_in_data1_) {
        value |= USB_BUF_CTRL_DATA1_PID;
    }
    control_in_data1_ = !control_in_data1_;
    writeBufferControl(&usb_dpram->ep_buf_ctrl[0].in, value);
}

// Zero-length DATA1 IN packet: the status stage of a host-to-device or no-data control transfer.
void UsbDevice::sendControlStatus() {
    control_stage_    = ControlStage::status_in;
    control_in_data1_ = true;
    writeBufferControl(&usb_dpram->ep_buf_ctrl[0].in, USB_BUF_CTRL_FULL | USB_BUF_CTRL_AVAIL | USB_BUF_CTRL_DATA1_PID);
}

void UsbDevice::armControlOut(uint16_t length) {
    uint32_t value = length | USB_BUF_CTRL_AVAIL;
    if (control_out_data1_) {
        value |= USB_BUF_CTRL_DATA1_PID;
    }
    control_out_data1_ = !control_out_data1_;
    writeBufferControl(&usb_dpram->ep_buf_ctrl[0].out, value);
}

void UsbDevice::stallControl() {
    stats_.control_stalls++;
    usb_dpram->ep_buf_ctrl[0].in  = USB_BUF_CTRL_STALL;
    usb_dpram->ep_buf_ctrl[0].out = USB_BUF_CTRL_STALL;
    USB_HW_SET->ep_stall_arm      = USB_EP_STALL_ARM_EP0_IN_BITS | USB_EP_STALL_ARM_EP0_OUT_BITS;
    control_stage_                = ControlStage::idle;
}

void UsbDevice::onControlInComplete() {
    switch (control_stage_) {
        case ControlStage::data_in:
            pumpControlIn();
            break;
        case ControlStage::status_in:
            if (address_pending_) {
                usb_hw->dev_addr_ctrl = pending_address_;
                address_pending_      = false;
            }
            control_stage_ = ControlStage::idle;
            break;
        default:
            control_stage_ = ControlStage::idle;
            break;
    }
}

void UsbDevice::onControlOutComplete(uint16_t length) {
    switch (control_stage_) {
        case ControlStage::status_out:
            control_stage_ = ControlStage::idle;
            break;

        case ControlStage::data_out: {
            UsbCdcPort* port    = portForInterface(current_setup_.index);
            const bool  handled = port != nullptr &&
                                 port->onControlOut(current_setup_, std::span<const uint8_t>(usb_dpram->ep0_buf_a, length));
            if (handled) {
                sendControlStatus();
            } else {
                stallControl();
            }
            break;
        }

        default:
            control_stage_ = ControlStage::idle;
            break;
    }
}

}  // namespace drivers::usb
