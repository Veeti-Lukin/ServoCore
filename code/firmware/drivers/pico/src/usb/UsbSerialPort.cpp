#include "drivers/usb/UsbSerialPort.h"

#include <pico/time.h>

#include <array>

#include "assert/assert.h"
#include "drivers/InterruptGuard.h"
#include "drivers/usb/UsbDevice.h"

namespace drivers::usb {

bool UsbSerialPort::isConnected() const { return device_->isConfigured() && open_ && !device_->isSuspended(); }

bool UsbSerialPort::flushTx() {
    const uint32_t started_at = time_us_32();
    do {
        InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
        // First, because losing the connection can also empty the ring, without the host having collected anything.
        if (!isConnected()) {
            return false;
        }
        if (tx_ring_buffer_.isEmpty() && !tx_endpoint_.isBusy()) {
            return true;
        }
    } while (time_us_32() - started_at < K_TX_TIMEOUT_US);
    return false;
}

/// ------------------------------ BufferedSerialCommunicationInterface ------------------------------

void UsbSerialPort::transmitByte(uint8_t byte) { transmitBytes(std::span(&byte, 1)); }

void UsbSerialPort::transmitBytes(std::span<uint8_t> bytes) {
    // Queue everything first so that the data leaves in full packets.
    for (uint8_t byte : bytes) {
        waitForTxRoom();
        InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
        if (!isConnected() && when_not_connected_ == WhenNotConnected::drop) {
            break;
        }
        // Still no room? Then the ring overwrites its oldest byte or rejects this one, as chosen in the constructor.
        const bool stored = tx_ring_buffer_.push(byte);
        if (!stored) {
            break;  // drop the rest as well
        }
    }
    InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
    sendNextPacketIfPossible();
}

size_t UsbSerialPort::getReceivedBytesAvailableAmount() {
    InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
    return rx_ring_buffer_.bytesAvailable();
}

uint8_t UsbSerialPort::readReceivedByte() {
    InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
    const uint8_t  byte = rx_ring_buffer_.pop();
    acceptNextPacketIfRoom();
    return byte;
}

size_t UsbSerialPort::readReceivedBytes(std::span<uint8_t> buffer) {
    InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
    size_t         count = 0;
    while (count < buffer.size() && !rx_ring_buffer_.isEmpty()) {
        buffer[count++] = rx_ring_buffer_.pop();
    }
    acceptNextPacketIfRoom();
    return count;
}

/// ------------------------------ Called by UsbDevice ------------------------------

void UsbSerialPort::reset() {
    notification_endpoint_.reset();
    rx_endpoint_.reset();
    tx_endpoint_.reset();
    tx_needs_empty_packet_ = false;
    rx_ring_buffer_.clear();
    setOpen(false);
}

void UsbSerialPort::setOpen(bool open) {
    open_ = open;
    if (open) {
        startSending();
    } else if (when_not_connected_ == WhenNotConnected::drop) {
        // The next program must not get the rest of an answer to this one. A packet already with the controller stays.
        tx_ring_buffer_.clear();
    }
}

void UsbSerialPort::onPacketSent() {
    tx_endpoint_.onComplete();
    sendNextPacketIfPossible();
}

void UsbSerialPort::onPacketReceived() {
    rx_endpoint_.onComplete();
    for (uint8_t byte : rx_endpoint_.receivedPacket()) {
        [[maybe_unused]] const bool stored = rx_ring_buffer_.push(byte);
        ASSERT_WITH_MESSAGE(stored, "acceptNextPacketIfRoom() accepted a packet that does not fit");
    }
    acceptNextPacketIfRoom();
}

void UsbSerialPort::startSending() {
    tx_packet_started_at_us_ = time_us_32();  // a packet from before may still be waiting
    sendNextPacketIfPossible();
}

void UsbSerialPort::acceptNextPacketIfRoom() {
    if (!device_->isConfigured() || rx_endpoint_.isBusy() || rx_endpoint_.isHalted()) {
        return;
    }
    if (rx_ring_buffer_.freeSpace() >= K_MAX_PACKET_SIZE) {
        rx_endpoint_.receive(K_MAX_PACKET_SIZE);
    }
}

void UsbSerialPort::restartEndpoint(UsbHwEndpoint& endpoint) {
    endpoint.restartAtData0();
    startSending();
    acceptNextPacketIfRoom();
}

/// ------------------------------ The port's own steps ------------------------------

void UsbSerialPort::sendNextPacketIfPossible() {
    if (!isConnected() || tx_endpoint_.isBusy() || tx_endpoint_.isHalted()) {
        return;
    }
    if (tx_ring_buffer_.isEmpty() && !tx_needs_empty_packet_) {
        return;
    }
    std::array<uint8_t, K_MAX_PACKET_SIZE> packet{};
    size_t                                 count = 0;
    while (count < packet.size() && !tx_ring_buffer_.isEmpty()) {
        packet[count++] = tx_ring_buffer_.pop();
    }
    // Only a packet shorter than 64 bytes tells the host that this was everything, so a full one is always followed by
    // another, even if that one is empty.
    tx_needs_empty_packet_   = (count == packet.size());
    tx_packet_started_at_us_ = time_us_32();
    tx_endpoint_.send(std::span(packet).first(count));
}

void UsbSerialPort::waitForTxRoom() {
    // The guard is released after every attempt, so that the interrupt can run and make room.
    while (isConnected()) {
        InterruptGuard guard(UsbDevice::K_NVIC_INTERRUPT_NUMBER);
        if (!tx_ring_buffer_.isFull()) {
            return;
        }
        sendNextPacketIfPossible();  // nobody has handed over a packet yet if this is one long transmitBytes()
        if (time_us_32() - tx_packet_started_at_us_ >= K_TX_TIMEOUT_US) {
            return;  // the host has stopped taking data
        }
    }
}

}  // namespace drivers::usb
