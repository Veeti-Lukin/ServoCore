#include "drivers/usb/UsbCdcPort.h"

#include <pico/time.h>

#include <array>
#include <cstring>

#include "drivers/InterruptGuard.h"
#include "drivers/usb/UsbDevice.h"

namespace drivers::usb {

/// ------------------------------ Connection state ------------------------------

bool UsbCdcPort::isConnected() const {
    return configured_ && dtr_ && device_ != nullptr && !device_->isSuspended() && device_->isVbusPresent();
}

/// ------------------------------ Device -> host ------------------------------

bool UsbCdcPort::enqueueTx(uint8_t byte) {
    if (!isConnected()) {
        device_->stats_.tx_drops++;
        return false;
    }
    {
        InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
        if (tx_ring_buffer_.push(byte)) {
            return true;
        }
        pumpTx();  // ring is full: make sure the endpoint is draining it before waiting
    }

    // Give the host a bounded amount of time to take a packet, letting the interrupt run in between attempts.
    const uint32_t started_at = time_us_32();
    while (isConnected() && (time_us_32() - started_at) < device_->config_.tx_block_timeout_us) {
        InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
        if (tx_ring_buffer_.push(byte)) {
            return true;
        }
    }
    device_->stats_.tx_drops++;
    return false;
}

void UsbCdcPort::transmitByte(uint8_t byte) {
    if (enqueueTx(byte)) {
        InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
        pumpTx();
    }
}

void UsbCdcPort::transmitBytes(std::span<uint8_t> bytes) {
    // Queue everything first so the data leaves in full packets rather than a one-byte packet followed by the rest.
    for (size_t i = 0; i < bytes.size(); i++) {
        if (!enqueueTx(bytes[i])) {
            // Not connected, or the host stopped taking data: the rest is dropped and counted as well.
            device_->stats_.tx_drops += static_cast<uint32_t>(bytes.size() - i - 1);
            break;
        }
    }
    InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
    pumpTx();
}

void UsbCdcPort::flushTx() {
    const uint32_t started_at = time_us_32();
    while (isConnected() && (time_us_32() - started_at) < device_->config_.tx_block_timeout_us) {
        InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
        if (tx_ring_buffer_.isEmpty() && !data_in_.busy) {
            return;
        }
    }
}

void UsbCdcPort::pumpTx() {
    if (!configured_ || data_in_.busy || tx_ring_buffer_.isEmpty()) {
        return;
    }
    std::array<uint8_t, K_FULL_SPEED_MAX_PACKET_SIZE> packet{};
    size_t                                            count = 0;
    while (count < packet.size() && !tx_ring_buffer_.isEmpty()) {
        packet[count++] = tx_ring_buffer_.pop();
    }
    UsbDevice::startIn(data_in_, std::span<const uint8_t>(packet.data(), count));
}

void UsbCdcPort::onDataInComplete() {
    // The host collected a packet; send the next one if there is anything queued.
    pumpTx();
}

/// ------------------------------ Host -> device ------------------------------

size_t UsbCdcPort::getReceivedBytesAvailableAmount() {
    InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
    return rx_ring_buffer_.bytesAvailable();
}

uint8_t UsbCdcPort::readReceivedByte() {
    InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
    const uint8_t  byte = rx_ring_buffer_.pop();
    armRxIfRoom();
    return byte;
}

size_t UsbCdcPort::readReceivedBytes(std::span<uint8_t> bytes) {
    InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
    size_t         count = 0;
    while (count < bytes.size() && !rx_ring_buffer_.isEmpty()) {
        bytes[count++] = rx_ring_buffer_.pop();
    }
    armRxIfRoom();
    return count;
}

void UsbCdcPort::onDataOutComplete(uint16_t length) {
    for (uint16_t i = 0; i < length; i++) {
        if (!rx_ring_buffer_.push(data_out_.buffer[i])) {
            device_->stats_.rx_overruns++;  // cannot happen while armRxIfRoom() is honoured
            break;
        }
    }
    armRxIfRoom();
}

void UsbCdcPort::armRxIfRoom() {
    if (!configured_ || data_out_.busy) {
        return;
    }
    // RingBuffer<size> holds at most size - 1 elements.
    const size_t free_space = (K_BUFFER_SIZE - 1) - rx_ring_buffer_.bytesAvailable();
    if (free_space >= K_FULL_SPEED_MAX_PACKET_SIZE) {
        UsbDevice::armOut(data_out_);
    }
}

/// ------------------------------ Lifecycle ------------------------------

void UsbCdcPort::onConfigured() {
    InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
    configured_ = true;
    clearBuffers();
    armRxIfRoom();
}

void UsbCdcPort::onDisconnected() {
    InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
    configured_ = false;
    dtr_        = false;
    rts_        = false;
    clearBuffers();
}

void UsbCdcPort::clearBuffers() {
    // RingBuffer has no clear().
    while (!tx_ring_buffer_.isEmpty()) tx_ring_buffer_.pop();
    while (!rx_ring_buffer_.isEmpty()) rx_ring_buffer_.pop();
}

/// ------------------------------ CDC class requests ------------------------------

int UsbCdcPort::onControlIn(const SetupPacket& setup, std::span<uint8_t> response) {
    if (setup.request == cdc::K_REQUEST_GET_LINE_CODING && response.size() >= sizeof(line_coding_)) {
        memcpy(response.data(), &line_coding_, sizeof(line_coding_));
        return sizeof(line_coding_);
    }
    return -1;
}

bool UsbCdcPort::onControlOut(const SetupPacket& setup, std::span<const uint8_t> data) {
    switch (setup.request) {
        case cdc::K_REQUEST_SET_LINE_CODING:
            if (data.size() >= sizeof(line_coding_)) {
                memcpy(&line_coding_, data.data(), sizeof(line_coding_));
            }
            return true;

        case cdc::K_REQUEST_SET_CONTROL_LINE_STATE: {
            const bool previous_dtr = dtr_;
            dtr_                    = (setup.value & cdc::K_CONTROL_LINE_DTR) != 0;
            rts_                    = (setup.value & cdc::K_CONTROL_LINE_RTS) != 0;

            // Bootloader "touch": a host that set 1200 baud and then drops DTR is asking us to reboot into the
            // ROM bootloader so it can flash new firmware without anyone pressing BOOTSEL.
            if (previous_dtr && !dtr_ && device_->config_.bootloader_touch_enabled &&
                line_coding_.baud_rate == cdc::K_BOOTLOADER_TOUCH_BAUD_RATE) {
                UsbDevice::rebootToBootloader();
            }
            return true;
        }

        case cdc::K_REQUEST_SEND_BREAK:
            return true;  // accepted, nothing to do on a virtual port

        default:
            return false;
    }
}

}  // namespace drivers::usb
