#ifndef USBCONTROLENDPOINT_H
#define USBCONTROLENDPOINT_H

#include <cstdint>
#include <span>

#include "drivers/usb/internal/UsbHwController.h"
#include "drivers/usb/internal/UsbHwEndpoint.h"
#include "drivers/usb/internal/usb_protocol.h"

namespace drivers::usb {

/**
 * @brief Endpoint 0: receives the host's requests and delivers the answers. Internal to UsbDevice, which decides what
 * the answers are.
 *
 * A request is a control transfer of up to three stages:
 *   1. Setup:  the host sends the request.
 *   2. Data:   one side sends data, if the request has any.
 *   3. Status: the side that received the data confirms with an empty packet. Without data, the device does.
 *
 * Answer every request with exactly one of replyWith(), acceptRequest() and rejectRequest(). If the host has data to
 * send first, call receiveData() and answer once it has arrived.
 *
 * Use it from the USB interrupt or with that interrupt masked.
 */
class UsbControlEndpoint {
public:
    explicit UsbControlEndpoint(UsbHwController& hw);

    /** @brief A request arrived: read it, and forget whatever was left of the previous one. */
    const SetupPacket& takeRequest();
    /** @brief The latest request again, for those that finish in a later interrupt. */
    [[nodiscard]] const SetupPacket& request() const { return request_; }

    /**
     * @brief Send `data` to the host, cut to the length it asked for.
     * @param data Must stay valid until it is sent. Never empty: use acceptRequest() or rejectRequest() for that.
     */
    void replyWith(std::span<const uint8_t> data);
    /** @brief Get ready for the data that comes with this request. Only one packet is supported. */
    void receiveData();
    /** @brief Confirm a request that has no data to send back. */
    void acceptRequest();
    /** @brief Tell the host that the request is not supported (a STALL). */
    void rejectRequest();

    /** @brief The host collected a packet. @return Whether it was the confirmation from acceptRequest(). */
    [[nodiscard]] bool onPacketSent();
    /** @brief A packet arrived. @return Whether it was the data asked for with receiveData(). */
    [[nodiscard]] bool onPacketReceived();
    /** @brief The data that arrived. Valid until the request is answered. */
    [[nodiscard]] std::span<const uint8_t> receivedData() const { return out_.receivedPacket(); }

    /** @brief Forget the current request and any packet still waiting. */
    void reset();

private:
    enum class Stage : uint8_t {
        idle,
        sending_data,
        waiting_for_confirmation,  // after sending_data
        receiving_data,
        sending_confirmation,  // after receiving_data, or right away when there is no data
    };

    void sendNextPacket();

    UsbHwController&         hw_;
    UsbHwEndpoint            out_;  // host -> device
    UsbHwEndpoint            in_;   // device -> host
    SetupPacket              request_{};
    Stage                    stage_ = Stage::idle;
    std::span<const uint8_t> data_left_;                   // what is still to be sent
    bool                     needs_empty_packet_ = false;  // to mark the end of the data, see replyWith()
};

}  // namespace drivers::usb

#endif  // USBCONTROLENDPOINT_H
