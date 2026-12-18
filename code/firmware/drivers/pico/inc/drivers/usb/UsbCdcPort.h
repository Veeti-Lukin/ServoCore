#ifndef USBCDCPORT_H
#define USBCDCPORT_H

#include <cstddef>
#include <cstdint>
#include <span>

#include "drivers/interfaces/BufferedSerialCommunicationInterface.h"
#include "drivers/usb/usb_protocol.h"
#include "utils/RingBuffer.h"

namespace drivers::usb {

class UsbDevice;

/** @brief Runtime state of one data endpoint. The hardware pointers are filled in by UsbDevice::init(). */
struct Endpoint {
    volatile uint32_t* buffer_control       = nullptr;  // this endpoint's buffer control register in DPRAM
    uint8_t*           buffer               = nullptr;  // this endpoint's 64-byte packet buffer in DPRAM
    bool               next_packet_is_data1 = false;
    /// IN: a packet has been handed to the controller and not yet collected. OUT: armed to receive.
    volatile bool busy                      = false;
};

/**
 * @brief One CDC ACM virtual serial port.
 *
 * Implements BufferedSerialCommunicationInterface so it can replace a UART underneath the serial communication
 * framework or debug_print without either noticing. Reception and transmission are interrupt driven through
 * UsbDevice; the ring buffers decouple them from the main loop.
 *
 * Differences from the UART driver that follow from USB being host-driven:
 *  - Transmit never blocks indefinitely. While the host is not connected (see isConnected()) bytes are dropped
 *    and counted; while it is connected but the TX ring is full, transmit waits at most
 *    K_TX_TIMEOUT_US before dropping.
 *  - Reception is flow controlled: the data OUT endpoint is only armed while the RX ring has room for a whole
 *    packet, so the host is NAKed rather than data being lost.
 *
 * The ports are owned by the application and handed to UsbDevice, which assigns each its index.
 */
class UsbCdcPort final : public interfaces::BufferedSerialCommunicationInterface {
public:
    /// Size of each ring buffer (holds one byte less). Must exceed one packet for receive flow control to work.
    static constexpr size_t K_BUFFER_SIZE = 256;
    static_assert(K_BUFFER_SIZE > K_FULL_SPEED_MAX_PACKET_SIZE + 1, "RX ring must hold at least one full packet");
    /// How long transmit waits for space in a full TX ring before dropping. Short, so a stuck host program cannot
    /// hold up the main loop for long.
    static constexpr uint32_t K_TX_TIMEOUT_US = 5000;

    /** @param pretty_name Name shown to people for this port. Must outlive the port; a string literal does. */
    explicit UsbCdcPort(const char* pretty_name) : pretty_name_(pretty_name) {}

    UsbCdcPort(const UsbCdcPort&)            = delete;
    UsbCdcPort& operator=(const UsbCdcPort&) = delete;

    /**
     * @brief Whether something on the host side is actually listening.
     *
     * True once the device is configured, the host has asserted DTR (a terminal or the control API opened the
     * port), the bus is not suspended and VBUS is present. Transmit drops data while this is false rather than
     * blocking, because unlike a UART nothing drains the buffer when no one is reading.
     */
    [[nodiscard]] bool isConnected() const;

    [[nodiscard]] bool                   getDtr() const { return dtr_; }
    [[nodiscard]] bool                   getRts() const { return rts_; }
    [[nodiscard]] const cdc::LineCoding& getLineCoding() const { return line_coding_; }

    /**
     * @brief Wait until everything queued has been handed to the host, or until the host stops taking data.
     *
     * Bounded by K_TX_TIMEOUT_US; returns early if the host disconnects.
     */
    void flushTx();

    /// ------------------------------ BufferedSerialCommunicationInterface ------------------------------
    void    transmitByte(uint8_t byte) override;
    void    transmitBytes(std::span<uint8_t> bytes) override;
    size_t  getReceivedBytesAvailableAmount() override;
    uint8_t readReceivedByte() override;
    size_t  readReceivedBytes(std::span<uint8_t> bytes) override;

private:
    /// Everything below is called by UsbDevice only. Callbacks marked (ISR) run from the USB interrupt.
    friend class UsbDevice;

    void attach(UsbDevice& device) { device_ = &device; }
    /** @brief CDC class request with a device-to-host data stage (ISR). Returns bytes written or -1 to STALL. */
    int  onControlIn(const SetupPacket& setup, std::span<uint8_t> response);
    /** @brief CDC class request with a host-to-device or no data stage (ISR). Returns false to STALL. */
    bool onControlOut(const SetupPacket& setup, std::span<const uint8_t> data);
    /** @brief The host selected the configuration: start receiving (ISR). */
    void onConfigured();
    /** @brief Bus reset, VBUS lost or host detached: forget all state (ISR or main loop). */
    void onDisconnected();
    /** @brief The host collected the packet on the data IN endpoint (ISR). */
    void onDataInComplete();
    /** @brief The host delivered a packet on the data OUT endpoint (ISR). */
    void onDataOutComplete(uint16_t length);

    /** @brief Queue one byte, applying the drop / bounded-wait policy. Returns false if it was dropped. */
    bool                 enqueueTx(uint8_t byte);
    /** @brief Hand the next packet from the TX ring to the controller. Call with the USB interrupt masked. */
    void                 pumpTx();
    /** @brief Arm the data OUT endpoint if the RX ring has room for a full packet. Call with the interrupt masked. */
    void                 armRxIfRoom();
    /** @brief Empty both rings. Call with the interrupt masked. */
    void                 clearBuffers();

    const char* pretty_name_;
    UsbDevice*  device_ = nullptr;
    Endpoint    data_out_;  // host -> device
    Endpoint    data_in_;   // device -> host

    volatile utils::RingBuffer<K_BUFFER_SIZE> tx_ring_buffer_;
    volatile utils::RingBuffer<K_BUFFER_SIZE> rx_ring_buffer_;

    volatile bool   configured_  = false;
    volatile bool   dtr_         = false;
    volatile bool   rts_         = false;
    cdc::LineCoding line_coding_ = {115200, 0, 0, 8};
};

}  // namespace drivers::usb

#endif  // USBCDCPORT_H
