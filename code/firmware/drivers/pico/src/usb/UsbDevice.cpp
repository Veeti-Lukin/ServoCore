#include "drivers/usb/UsbDevice.h"

#include <pico/unique_id.h>

#include <cstring>

#include "assert/assert.h"

namespace drivers::usb {

namespace {

bool isValidPowerConfig(const DeviceConfig& config) { return config.max_power_ma <= (config.self_powered ? 100 : 500); }

}  // namespace

/// ------------------------------ Construction / lifecycle ------------------------------

UsbDevice::UsbDevice(const DeviceConfig& config, std::initializer_list<UsbSerialPort*> ports,
                     std::optional<uint8_t> vbus_detect_pin)
    : config_(config), hw_(vbus_detect_pin) {
    ASSERT_WITH_MESSAGE(ports.size() > 0 && ports.size() <= K_MAX_PORTS, "Need 1 to K_MAX_PORTS ports");
    ASSERT_WITH_MESSAGE(isValidPowerConfig(config_), "max_power_ma must be at most 500, or 100 when self-powered");

    for (UsbSerialPort* port : ports) {
        ASSERT_WITH_MESSAGE(port != nullptr, "UsbDevice was given a null port");
        port->attach(*this);
        ports_[num_ports_++] = port;
    }

    device_descriptor_        = makeDeviceDescriptor(config_);
    configuration_descriptor_ = writeConfigurationDescriptor(config_, num_ports_, configuration_descriptor_buffer_);
}

void UsbDevice::init() {
    // The chip's unique ID, so that a PC can tell boards apart and keeps each one's COM port number.
    pico_get_unique_board_id_string(unique_serial_, sizeof(unique_serial_));

    hw_.reset();
    enablePortEndpoints();
    resetSession();

    // From here on the interrupt can run, so everything it uses must be set up above.
    hw_.announceToHost();
}

/// ------------------------------ Interrupt handling ------------------------------

void UsbDevice::handleInterrupt() {
    const UsbEvents events = hw_.takeEvents();

    if (events.vbus_lost || events.bus_reset) {
        resetSession();
    }
    if (events.suspended) {
        suspended_ = true;
    }
    if (suspended_ && (events.resumed || events.new_request)) {  // a request also means the bus is active again
        suspended_ = false;
        for (UsbSerialPort* port : ports()) {
            port->startSending();
        }
    }

    // Endpoint 0: go on with the current request.
    if (events.packetSent(0)) {
        const bool host_has_confirmation = control_.onPacketSent();
        if (host_has_confirmation) {
            onRequestConfirmed(control_.request());
        }
    }
    if (events.packetReceived(0)) {
        const bool request_data_arrived = control_.onPacketReceived();
        if (request_data_arrived) {
            finishClassRequest(control_.request(), control_.receivedData());
        }
    }

    for (size_t i = 0; i < num_ports_; i++) {
        if (events.packetSent(dataEndpoint(i))) {
            ports_[i]->onPacketSent();
        }
        if (events.packetReceived(dataEndpoint(i))) {
            ports_[i]->onPacketReceived();
        }
    }

    // Last, because the finished packets above belong to the previous request.
    if (events.new_request) {
        handleRequest();
    }
}

/// ------------------------------ Setting up and starting over ------------------------------

void UsbDevice::enablePortEndpoints() {
    for (size_t i = 0; i < num_ports_; i++) {
        // The standard wants a notification endpoint on every port, for things like "ring". Nothing is ever sent on it.
        const uint8_t notification_in = notificationEndpoint(i) | K_ENDPOINT_DIRECTION_IN;
        const uint8_t data_out        = dataEndpoint(i) | K_ENDPOINT_DIRECTION_OUT;
        const uint8_t data_in         = dataEndpoint(i) | K_ENDPOINT_DIRECTION_IN;

        ports_[i]->setEndpoints(hw_.enableEndpoint(notification_in, K_TRANSFER_TYPE_INTERRUPT),
                                hw_.enableEndpoint(data_out, K_TRANSFER_TYPE_BULK),
                                hw_.enableEndpoint(data_in, K_TRANSFER_TYPE_BULK));
    }
}

void UsbDevice::resetSession() {
    configured_ = false;
    suspended_  = false;
    hw_.setAddress(0);
    control_.reset();
    for (UsbSerialPort* port : ports()) {
        port->reset();
    }
}

/// ------------------------------ Requests from the host ------------------------------

void UsbDevice::handleRequest() {
    const SetupPacket& request = control_.takeRequest();

    switch (request.request_type & K_REQUEST_TYPE_MASK) {
        case K_REQUEST_TYPE_STANDARD:
            handleStandardRequest(request);
            break;
        case K_REQUEST_TYPE_CLASS:
            handleClassRequest(request);
            break;
        default:
            control_.rejectRequest();
            break;
    }
}

void UsbDevice::handleStandardRequest(const SetupPacket& request) {
    switch (request.request) {
        case K_REQUEST_SET_ADDRESS:
            // The confirmation still goes out from the old address: onRequestConfirmed() sets the new one.
            control_.acceptRequest();
            break;

        case K_REQUEST_SET_CONFIGURATION:
            if (request.value != 0 && request.value != K_CONFIGURATION_NUMBER) {
                control_.rejectRequest();
                break;
            }
            // 0 means "not configured", and a host may also configure again: start over either way.
            configured_ = (request.value != 0);
            for (UsbSerialPort* port : ports()) {
                port->reset();
                port->acceptNextPacketIfRoom();  // does nothing when not configured
            }
            control_.acceptRequest();
            break;

        case K_REQUEST_GET_CONFIGURATION:
            reply_buffer_[0] = configured_ ? K_CONFIGURATION_NUMBER : 0;
            control_.replyWith(std::span(reply_buffer_, 1));
            break;

        case K_REQUEST_GET_DESCRIPTOR:
            handleGetDescriptor(request);
            break;

        case K_REQUEST_GET_STATUS:
            handleGetStatus(request);
            break;

        case K_REQUEST_GET_INTERFACE:
            if (portForRequest(request) == nullptr) {
                control_.rejectRequest();
                break;
            }
            reply_buffer_[0] = 0;  // an interface can have several variants to choose from; ours have only number 0
            control_.replyWith(std::span(reply_buffer_, 1));
            break;

        case K_REQUEST_SET_INTERFACE:
            handleSetInterface(request);
            break;

        case K_REQUEST_SET_FEATURE:
        case K_REQUEST_CLEAR_FEATURE:
            handleFeature(request);
            break;

        default:
            control_.rejectRequest();
            break;
    }
}

void UsbDevice::handleGetStatus(const SetupPacket& request) {
    bool lowest_bit = false;  // the only one we ever set

    switch (request.request_type & K_REQUEST_RECIPIENT_MASK) {
        case K_REQUEST_RECIPIENT_DEVICE:
            lowest_bit = config_.self_powered;
            break;

        case K_REQUEST_RECIPIENT_INTERFACE:
            if (portForRequest(request) == nullptr) {
                control_.rejectRequest();
                return;
            }
            break;  // the standard defines no status bits for an interface

        case K_REQUEST_RECIPIENT_ENDPOINT: {
            const uint8_t address = static_cast<uint8_t>(request.index & 0xFF);
            if ((address & ~K_ENDPOINT_DIRECTION_IN) == 0) {
                break;  // endpoint 0 is never halted
            }
            const UsbHwEndpoint* endpoint = findPortEndpoint(address);
            if (endpoint == nullptr) {
                control_.rejectRequest();
                return;
            }
            lowest_bit = endpoint->isHalted();
            break;
        }

        default:
            control_.rejectRequest();
            return;
    }

    reply_buffer_[0] = lowest_bit ? 1 : 0;
    reply_buffer_[1] = 0;
    control_.replyWith(std::span(reply_buffer_, 2));
}

void UsbDevice::handleSetInterface(const SetupPacket& request) {
    UsbSerialPort* port = portForRequest(request);
    if (port == nullptr || request.value != 0) {  // number 0 is the only variant, see K_REQUEST_GET_INTERFACE
        control_.rejectRequest();
        return;
    }
    // There is nothing to choose between, but the host starts the interface's endpoints over.
    if (isControlInterface(static_cast<uint8_t>(request.index & 0xFF))) {
        port->restartEndpoint(port->notificationEndpoint());
    } else {
        port->restartEndpoint(port->rxEndpoint());
        port->restartEndpoint(port->txEndpoint());
    }
    control_.acceptRequest();
}

void UsbDevice::handleFeature(const SetupPacket& request) {
    const bool is_endpoint_halt = (request.request_type & K_REQUEST_RECIPIENT_MASK) == K_REQUEST_RECIPIENT_ENDPOINT &&
                                  request.value == K_FEATURE_ENDPOINT_HALT;
    const uint8_t  address      = static_cast<uint8_t>(request.index & 0xFF);
    UsbHwEndpoint* endpoint     = is_endpoint_halt ? findPortEndpoint(address) : nullptr;
    if (endpoint == nullptr) {
        control_.rejectRequest();
        return;
    }
    if (request.request == K_REQUEST_SET_FEATURE) {
        endpoint->halt();
    } else {
        // The host also sends this without a halt, to start the endpoint over after an error.
        ports_[portOfEndpoint(address & 0x0F)]->restartEndpoint(*endpoint);
    }
    control_.acceptRequest();
}

void UsbDevice::handleGetDescriptor(const SetupPacket& request) {
    const uint8_t type  = static_cast<uint8_t>(request.value >> 8);
    const uint8_t index = static_cast<uint8_t>(request.value & 0xFF);

    switch (type) {
        case K_DESCRIPTOR_TYPE_DEVICE:
            control_.replyWith(device_descriptor_);
            break;

        case K_DESCRIPTOR_TYPE_CONFIGURATION:
            if (index != 0) {  // counts from 0, unlike K_CONFIGURATION_NUMBER, and there is only one
                control_.rejectRequest();
                break;
            }
            control_.replyWith(configuration_descriptor_);
            break;

        case K_DESCRIPTOR_TYPE_STRING:
            handleGetStringDescriptor(index);
            break;

        default:
            // E.g. the device qualifier, which only devices with a faster mode have.
            control_.rejectRequest();
            break;
    }
}

void UsbDevice::handleGetStringDescriptor(uint8_t index) {
    if (index == 0) {
        control_.replyWith(writeLanguageDescriptor(reply_buffer_));
        return;
    }
    const char* text = findString(index);
    if (text == nullptr) {
        control_.rejectRequest();
        return;
    }
    control_.replyWith(writeStringDescriptor(text, reply_buffer_));
}

const char* UsbDevice::findString(uint8_t index) const {
    switch (index) {
        case K_STRING_INDEX_MANUFACTURER:
            return config_.pretty_manufacturer_name;
        case K_STRING_INDEX_PRODUCT:
            return config_.pretty_product_name;
        case K_STRING_INDEX_SERIAL:
            return unique_serial_;
        default:
            for (size_t i = 0; i < num_ports_; i++) {
                if (portNameString(i) == index) {
                    return ports_[i]->prettyName();
                }
            }
            return nullptr;
    }
}

void UsbDevice::handleClassRequest(const SetupPacket& request) {
    if (request.request_type & K_REQUEST_DIRECTION_IN) {
        const UsbSerialPort* port = portForRequest(request);
        if (port != nullptr && request.request == cdc::K_REQUEST_GET_LINE_CODING) {
            memcpy(reply_buffer_, &port->lineCoding(), sizeof(cdc::LineCoding));
            control_.replyWith(std::span(reply_buffer_, sizeof(cdc::LineCoding)));
        } else {
            control_.rejectRequest();
        }
    } else if (request.length == 0) {
        finishClassRequest(request, {});
    } else {
        control_.receiveData();  // handleInterrupt() calls finishClassRequest() once the data is here
    }
}

void UsbDevice::finishClassRequest(const SetupPacket& request, std::span<const uint8_t> data) {
    UsbSerialPort* port = portForRequest(request);
    if (port == nullptr) {
        control_.rejectRequest();
        return;
    }
    switch (request.request) {
        case cdc::K_REQUEST_SET_CONTROL_LINE_STATE:
            port->setOpen((request.value & cdc::K_CONTROL_LINE_DTR) != 0);
            control_.acceptRequest();
            break;

        case cdc::K_REQUEST_SET_LINE_CODING: {
            if (data.size() != sizeof(cdc::LineCoding)) {
                control_.rejectRequest();
                break;
            }
            cdc::LineCoding line_coding;
            memcpy(&line_coding, data.data(), sizeof(line_coding));
            port->setLineCoding(line_coding);
            control_.acceptRequest();
            break;
        }

        case cdc::K_REQUEST_SEND_BREAK:
            control_.acceptRequest();  // nothing to do on a virtual port
            break;

        default:
            control_.rejectRequest();
            break;
    }
}

UsbSerialPort* UsbDevice::portForRequest(const SetupPacket& request) {
    const uint8_t interface_number = static_cast<uint8_t>(request.index & 0xFF);
    const uint8_t port             = portOfInterface(interface_number);
    return configured_ && port < num_ports_ ? ports_[port] : nullptr;
}

UsbHwEndpoint* UsbDevice::findPortEndpoint(uint8_t address) {
    for (size_t i = 0; configured_ && i < num_ports_; i++) {
        if (address == (notificationEndpoint(i) | K_ENDPOINT_DIRECTION_IN)) {
            return &ports_[i]->notificationEndpoint();
        }
        if (address == (dataEndpoint(i) | K_ENDPOINT_DIRECTION_OUT)) {
            return &ports_[i]->rxEndpoint();
        }
        if (address == (dataEndpoint(i) | K_ENDPOINT_DIRECTION_IN)) {
            return &ports_[i]->txEndpoint();
        }
    }
    return nullptr;
}

void UsbDevice::onRequestConfirmed(const SetupPacket& request) {
    const bool is_standard = (request.request_type & K_REQUEST_TYPE_MASK) == K_REQUEST_TYPE_STANDARD;
    if (is_standard && request.request == K_REQUEST_SET_ADDRESS) {
        hw_.setAddress(request.value & 0x7F);  // addresses have 7 bits
    }
}

}  // namespace drivers::usb
