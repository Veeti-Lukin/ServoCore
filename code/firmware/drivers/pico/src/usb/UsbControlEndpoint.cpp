#include "drivers/usb/internal/UsbControlEndpoint.h"

#include <algorithm>

#include "assert/assert.h"

namespace drivers::usb {

UsbControlEndpoint::UsbControlEndpoint(UsbHwController& hw)
    : hw_(hw), out_(hw.controlEndpoint(K_ENDPOINT_DIRECTION_OUT)), in_(hw.controlEndpoint(K_ENDPOINT_DIRECTION_IN)) {}

const SetupPacket& UsbControlEndpoint::takeRequest() {
    request_ = hw_.takeRequest();

    reset();  // the host may have given up on the previous request with a packet still waiting
    in_.continueAtData1();
    out_.continueAtData1();
    return request_;
}

void UsbControlEndpoint::replyWith(std::span<const uint8_t> data) {
    ASSERT_WITH_MESSAGE(!data.empty(), "Nothing to reply with: use rejectRequest()");
    if (request_.length == 0) {
        // The host asked for no data, so only the confirmation is left.
        acceptRequest();
        return;
    }
    data_left_          = data.first(std::min<size_t>(data.size(), request_.length));
    // The host knows the data is over when it has all it asked for, or when a packet is shorter than 64 bytes. If
    // neither will happen, an empty packet must follow.
    needs_empty_packet_ = (data_left_.size() < request_.length) && (data_left_.size() % K_MAX_PACKET_SIZE == 0);
    stage_              = Stage::sending_data;
    sendNextPacket();
}

void UsbControlEndpoint::receiveData() {
    stage_ = Stage::receiving_data;
    out_.receive(std::min<uint16_t>(request_.length, K_MAX_PACKET_SIZE));
}

void UsbControlEndpoint::acceptRequest() {
    stage_ = Stage::sending_confirmation;
    in_.send({});
}

void UsbControlEndpoint::rejectRequest() {
    hw_.stallControlEndpoint();
    stage_ = Stage::idle;
}

bool UsbControlEndpoint::onPacketSent() {
    in_.onComplete();
    if (stage_ == Stage::sending_data) {
        sendNextPacket();
        return false;
    }
    const bool was_confirmation = (stage_ == Stage::sending_confirmation);
    stage_                      = Stage::idle;
    return was_confirmation;
}

bool UsbControlEndpoint::onPacketReceived() {
    out_.onComplete();
    const bool was_data = (stage_ == Stage::receiving_data);
    stage_              = Stage::idle;
    return was_data;
}

void UsbControlEndpoint::reset() {
    in_.reset();
    out_.reset();
    stage_ = Stage::idle;
}

void UsbControlEndpoint::sendNextPacket() {
    if (data_left_.empty()) {
        if (!needs_empty_packet_) {
            stage_ = Stage::waiting_for_confirmation;
            out_.receive(0);
            return;
        }
        needs_empty_packet_ = false;  // this is it
    }
    const size_t length = std::min<size_t>(data_left_.size(), K_MAX_PACKET_SIZE);
    in_.send(data_left_.first(length));
    data_left_ = data_left_.subspan(length);
}

}  // namespace drivers::usb
