#ifndef USBSERIALPORT_H
#define USBSERIALPORT_H

#include <cstddef>
#include <cstdint>
#include <span>

#include "drivers/interfaces/BufferedSerialCommunicationInterface.h"
#include "drivers/usb/internal/UsbHwEndpoint.h"
#include "drivers/usb/internal/usb_protocol.h"
#include "utils/RingBuffer.h"

namespace drivers::usb {

class UsbDevice;

/// What a port does with bytes to send while it is not connected, see UsbSerialPort::isConnected().
enum class WhenNotConnected : uint8_t {
    drop,          ///< forget them.
    queue_latest,  ///< keep the newest ones and send them once it is connected.
};

/**
 * @brief One serial port over USB, a COM port on the PC. Can replace a UART.
 *
 * New to USB? The start of UsbDevice.h explains the terms. In the USB standard this kind of port is called CDC ACM.
 *
 * Unlike with a UART, the host (the PC) decides when data moves:
 *  - Sending can lose data: when no program has the port open (see WhenNotConnected), or when the buffer is full and
 *    the host has collected nothing for K_TX_TIMEOUT_US.
 *  - Receiving does not: when the buffer is full, the host has to wait.
 *
 * The application owns the ports. Use a port only after it was given to a UsbDevice; UsbDevice::init() may come later.
 */
class UsbSerialPort final : public interfaces::BufferedSerialCommunicationInterface {
public:
    /// Size of each ring buffer.
    static constexpr size_t K_BUFFER_SIZE = 256;
    static_assert(K_BUFFER_SIZE > K_MAX_PACKET_SIZE, "RX ring must hold a full packet, or nothing is ever received");
    /// When the send buffer is full, sending waits for the host to collect a packet. If that takes longer than this,
    /// the program on the host is probably stuck, so sending gives up instead of blocking the main loop.
    static constexpr uint32_t K_TX_TIMEOUT_US = 5000;

    /**
     * @param pretty_name        Name shown to people, with the same limits as the names in DeviceConfig.
     * @param when_not_connected What to do with bytes to send while the port is not connected.
     */
    explicit UsbSerialPort(const char* pretty_name, WhenNotConnected when_not_connected = WhenNotConnected::drop)
        : pretty_name_(pretty_name),
          when_not_connected_(when_not_connected),
          tx_ring_buffer_(when_not_connected == WhenNotConnected::queue_latest ? utils::WhenFull::overwrite_oldest
                                                                               : utils::WhenFull::reject_new) {}

    UsbSerialPort(const UsbSerialPort&)            = delete;
    UsbSerialPort& operator=(const UsbSerialPort&) = delete;

    /** @brief Whether sent bytes can reach a program now: one has the port open, and the bus is not suspended. */
    [[nodiscard]] bool isConnected() const;

    /**
     * @brief Wait until the host has collected everything that is queued, but at most K_TX_TIMEOUT_US.
     * @return Whether it has. Always false, without waiting, when not connected.
     */
    [[nodiscard]] bool flushTx();

    /// ------------------------------ BufferedSerialCommunicationInterface ------------------------------
    void    transmitByte(uint8_t byte) override;
    void    transmitBytes(std::span<uint8_t> bytes) override;
    size_t  getReceivedBytesAvailableAmount() override;
    uint8_t readReceivedByte() override;
    size_t  readReceivedBytes(std::span<uint8_t> buffer) override;

private:
    // The application must not call anything below. UsbDevice calls only the functions in the first block.
    friend class UsbDevice;

    // ---- Called by UsbDevice, from the USB interrupt or before it can run ----
    void attach(const UsbDevice& device) { device_ = &device; }
    void setEndpoints(const UsbHwEndpoint& notification_endpoint, const UsbHwEndpoint& rx_endpoint,
                      const UsbHwEndpoint& tx_endpoint) {
        notification_endpoint_ = notification_endpoint;
        rx_endpoint_           = rx_endpoint;
        tx_endpoint_           = tx_endpoint;
    }
    [[nodiscard]] UsbHwEndpoint& notificationEndpoint() { return notification_endpoint_; }
    [[nodiscard]] UsbHwEndpoint& rxEndpoint() { return rx_endpoint_; }
    [[nodiscard]] UsbHwEndpoint& txEndpoint() { return tx_endpoint_; }
    /** @brief Start over: closed, no packet waiting, nothing received and (unless queued for later) nothing to send. */
    void reset();
    /** @brief A program on the host opened or closed the port. The host may repeat this without a change. */
    void setOpen(bool open);
    /** @brief The host collected the packet waiting to be sent. */
    void onPacketSent();
    /** @brief A packet from the host arrived. */
    void onPacketReceived();
    /** @brief Connected (again): send what was queued, and give the host the full K_TX_TIMEOUT_US to collect it. */
    void startSending();
    /** @brief Let the host send one more packet, if configured, not halted and the RX ring has room for a full one.
     *         Without room the controller turns the host away by itself, and the host keeps trying. */
    void acceptNextPacketIfRoom();
    /** @brief The host starts one of this port's endpoints over: end its halt, if any, and carry on. */
    void restartEndpoint(UsbHwEndpoint& endpoint);

    [[nodiscard]] const char*            prettyName() const { return pretty_name_; }
    [[nodiscard]] const cdc::LineCoding& lineCoding() const { return line_coding_; }
    void setLineCoding(const cdc::LineCoding& line_coding) { line_coding_ = line_coding; }

    // ---- The port's own steps ----
    /** @brief Hand over the next packet, if connected, not halted, none is waiting and there is something to send. Not
     *         from the main loop without masking the interrupt. */
    void sendNextPacketIfPossible();
    /** @brief Wait until the TX ring has room, the host stops taking data or the port is not connected. Only for the
     *         main loop. */
    void waitForTxRoom();

    const char*            pretty_name_;
    const WhenNotConnected when_not_connected_;
    const UsbDevice*       device_ = nullptr;
    UsbHwEndpoint          notification_endpoint_;  // the standard wants one; nothing is ever sent on it
    UsbHwEndpoint          rx_endpoint_;
    UsbHwEndpoint          tx_endpoint_;

    volatile utils::RingBuffer<K_BUFFER_SIZE> tx_ring_buffer_;
    volatile utils::RingBuffer<K_BUFFER_SIZE> rx_ring_buffer_;

    volatile bool open_                    = false;
    bool          tx_needs_empty_packet_   = false;  // see sendNextPacketIfPossible()
    uint32_t      tx_packet_started_at_us_ = 0;      // since when the host has had a packet to collect

    /// Baud rate and so on. They change nothing on a virtual port, but the host can read back what it set.
    cdc::LineCoding line_coding_           = {115200, 0, 0, 8};
};

}  // namespace drivers::usb

#endif  // USBSERIALPORT_H
