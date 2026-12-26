#ifndef USBHWENDPOINT_H
#define USBHWENDPOINT_H

#include <cstdint>
#include <span>

namespace drivers::usb {

/**
 * @brief The hardware side of one endpoint in one direction: moves one packet of at most 64 bytes at a time. It does
 * not know what is in the packets. Get one from UsbHwController.
 *
 * Packets are numbered alternately DATA0 and DATA1, so that either side notices when one was lost or repeated. This
 * class keeps count. Use it from the USB interrupt or with that interrupt masked.
 */
class UsbHwEndpoint {
public:
    UsbHwEndpoint() = default;
    /**
     * @param buffer_control This endpoint's buffer control register in DPRAM, the memory shared with the controller.
     * @param buffer         This endpoint's 64-byte packet buffer in DPRAM.
     */
    UsbHwEndpoint(volatile uint32_t* buffer_control, uint8_t* buffer)
        : buffer_control_(buffer_control), buffer_(buffer) {}

    /** @brief IN endpoint: hand one packet to the controller, which sends it when the host asks for data. */
    void send(std::span<const uint8_t> packet);
    /** @brief OUT endpoint: get ready to receive one packet of at most `max_length` bytes. */
    void receive(uint16_t max_length);

    /** @brief Whether the last send() or receive() is still waiting for the host. */
    [[nodiscard]] bool isBusy() const { return busy_; }
    /** @brief Call this when UsbEvents says that the packet was collected or received. */
    void               onComplete() { busy_ = false; }
    /** @brief OUT endpoint: the packet that was received. Valid until the next receive(), and on endpoint 0 also only
     *         until the next send(): its two directions share one buffer. */
    [[nodiscard]] std::span<const uint8_t> receivedPacket() const;

    /** @brief Forget any waiting packet and start over at DATA0. */
    void reset();
    /** @brief Start over at DATA0 and end a halt, but keep a waiting packet. For when the host starts over too. */
    void restartAtData0();
    /** @brief Answer the host with a STALL until restartAtData0() or reset(). A waiting packet is kept for later. Do
     *         not call send() or receive() meanwhile. */
    void halt();
    [[nodiscard]] bool isHalted() const { return halted_; }
    /** @brief Make the next packet DATA1: every control transfer starts its data and status stages with it. */
    void continueAtData1() { next_packet_is_data1_ = true; }

private:
    void     giveBufferToController(uint32_t length_and_flags);
    /**
     * @brief Take the buffer back from the controller, which may be using it right now.
     * @return The buffer control register from just before. USB_BUF_CTRL_AVAIL in it means that the packet was still
     *         waiting. Otherwise there was none, or it has just finished and UsbEvents will still say so.
     */
    uint32_t takeBufferFromController();
    /// This endpoint's bit in the controller's registers that have one per endpoint.
    [[nodiscard]] uint32_t endpointBit() const;

    volatile uint32_t* buffer_control_       = nullptr;
    uint8_t*           buffer_               = nullptr;
    bool               next_packet_is_data1_ = false;
    volatile bool      busy_                 = false;
    bool               halted_               = false;
};

}  // namespace drivers::usb

#endif  // USBHWENDPOINT_H
