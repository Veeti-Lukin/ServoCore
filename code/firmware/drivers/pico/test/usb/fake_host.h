#ifndef FAKEHOST_H
#define FAKEHOST_H
// Plays the USB host and the controller: writes requests, collects and delivers packets, raises bus events, and
// calls the device's interrupt handler.
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "drivers/usb/UsbDevice.h"
#include "drivers/usb/internal/usb_protocol.h"
#include "hardware/structs/usb.h"
#include "hardware/structs/usb_dpram.h"

class FakeHost {
public:
    explicit FakeHost(drivers::usb::UsbDevice& device) : device_(device) {}

    /// Raised together with the next interrupt, as when the device was too busy to handle them one at a time.
    uint32_t pending_interrupts = 0;

    /// Like the controller: only interrupts the driver enabled fire, and each keeps firing until its flag is cleared.
    void fireInterrupt(uint32_t ints) {
        const uint32_t raised = (ints | pending_interrupts) & usb_hw->inte;
        const uint32_t flags  = statusFlags(raised);
        pending_interrupts    = 0;

        usb_hw->sie_status |= flags;
        usb_hw->ints = raised;
        device_.handleInterrupt();
        usb_hw->ints = 0;

        EXPECT_EQ(usb_hw->sie_status & flags, 0u) << "not cleared: the interrupt would fire forever";
        EXPECT_EQ(uint32_t{usb_hw->buf_status}, 0u) << "not cleared: the interrupt would fire forever";
        EXPECT_EQ(uint32_t{usb_hw->abort}, 0u) << "not cleared: the endpoint would never answer again";
        EXPECT_EQ(uint32_t{usb_hw->abort_done}, 0u) << "not cleared: the next abort would not be waited for";
    }

    void busReset() { fireInterrupt(USB_INTS_BUS_RESET_BITS); }
    void plugIn() {
        usb_hw->sie_status |= USB_SIE_STATUS_VBUS_DETECTED_BITS;
        fireInterrupt(USB_INTS_DEV_CONN_DIS_BITS);
    }
    void unplug() {
        usb_hw->sie_status &= ~USB_SIE_STATUS_VBUS_DETECTED_BITS;
        fireInterrupt(USB_INTS_DEV_CONN_DIS_BITS);
    }
    void suspend() { fireInterrupt(USB_INTS_DEV_SUSPEND_BITS); }
    void resume() { fireInterrupt(USB_INTS_DEV_RESUME_FROM_HOST_BITS); }

    void sendSetup(uint8_t request_type, uint8_t request, uint16_t value, uint16_t index, uint16_t length) {
        const uint8_t packet[8] = {request_type, request,   lo(value),  hi(value),
                                   lo(index),    hi(index), lo(length), hi(length)};
        memcpy(const_cast<uint8_t*>(usb_dpram->setup_packet), packet, 8);
        usb_hw->ep_stall_arm = 0;  // the controller does this on every new request
        fireInterrupt(USB_INTS_SETUP_REQ_BITS);
    }

    /// For every packet collected so far, per IN endpoint: true = DATA1, false = DATA0.
    std::vector<bool> in_pids[16];
    /// Whether the next packet on this OUT endpoint must be DATA1.
    static bool outExpectsData1(uint8_t n) { return (usb_dpram->ep_buf_ctrl[n].out & USB_BUF_CTRL_DATA1_PID) != 0; }

    /// The controller sends the STALL only when it is armed as well.
    bool controlIsStalled() const {
        return usb_hw->ep_stall_arm != 0 && (usb_dpram->ep_buf_ctrl[0].in & USB_BUF_CTRL_STALL) != 0;
    }

    /// A whole request that asks for data. Returns the data, and the size of each packet in `packet_sizes`.
    std::vector<uint8_t> controlTransferIn(uint8_t request_type, uint8_t request, uint16_t value, uint16_t index,
                                           uint16_t length, std::vector<int>* packet_sizes = nullptr) {
        sendSetup(request_type, request, value, index, length);
        std::vector<uint8_t> all;
        for (int guard = 0; guard < 40; guard++) {
            if (controlIsStalled() || outArmed(0) || !inArmed(0)) break;
            std::vector<uint8_t> packet = collectIn(0);
            if (packet_sizes) packet_sizes->push_back(static_cast<int>(packet.size()));
            all.insert(all.end(), packet.begin(), packet.end());
        }
        if (outArmed(0)) sendOut(0, nullptr, 0);  // status stage
        return all;
    }

    /// A whole request without data, or with data for the device.
    void controlTransferOut(uint8_t request_type, uint8_t request, uint16_t value, uint16_t index,
                            const uint8_t* data = nullptr, uint16_t length = 0) {
        sendSetup(request_type, request, value, index, length);
        if (length && outArmed(0)) sendOut(0, data, length);
        if (inArmed(0)) collectIn(0);
    }

    /// ---- packets on any endpoint (0 = control) ----
    static uint16_t bufferOffset(uint8_t endpoint_number, bool is_in) {
        if (endpoint_number == 0) return offsetof(usb_device_dpram_t, ep0_buf_a);
        return (is_in ? usb_dpram->ep_ctrl[endpoint_number - 1].in : usb_dpram->ep_ctrl[endpoint_number - 1].out) &
               0xFFFF;
    }
    static bool inArmed(uint8_t n) { return (usb_dpram->ep_buf_ctrl[n].in & USB_BUF_CTRL_AVAIL) != 0; }
    static bool outArmed(uint8_t n) { return (usb_dpram->ep_buf_ctrl[n].out & USB_BUF_CTRL_AVAIL) != 0; }

    /// Whether the driver asked for an interrupt after every packet on this endpoint.
    static bool reportsPackets(uint8_t n, bool is_in) {
        if (n == 0) return (usb_hw->sie_ctrl & USB_SIE_CTRL_EP0_INT_1BUF_BITS) != 0;
        const uint32_t control = is_in ? usb_dpram->ep_ctrl[n - 1].in : usb_dpram->ep_ctrl[n - 1].out;
        return (control & EP_CTRL_INTERRUPT_PER_BUFFER) != 0;
    }

    /// Collect the packet the device offered on IN endpoint n and acknowledge it.
    std::vector<uint8_t> collectIn(uint8_t n) {
        if (!inArmed(n)) throw std::logic_error("the device offered no packet");
        EXPECT_TRUE(usb_dpram->ep_buf_ctrl[n].in & USB_BUF_CTRL_FULL) << "the controller sends only full buffers";
        EXPECT_TRUE(reportsPackets(n, true)) << "the driver would never hear that the packet was sent";
        const uint16_t length = usb_dpram->ep_buf_ctrl[n].in & USB_BUF_CTRL_LEN_MASK;
        in_pids[n].push_back((usb_dpram->ep_buf_ctrl[n].in & USB_BUF_CTRL_DATA1_PID) != 0);
        const uint8_t*       buffer = reinterpret_cast<const uint8_t*>(usb_dpram) + bufferOffset(n, true);
        std::vector<uint8_t> payload(buffer, buffer + length);
        usb_dpram->ep_buf_ctrl[n].in &= ~(USB_BUF_CTRL_AVAIL | USB_BUF_CTRL_FULL);
        usb_hw->buf_status = 1u << (n * 2);
        fireInterrupt(USB_INTS_BUFF_STATUS_BITS);
        return payload;
    }

    /// Deliver a packet into the armed OUT endpoint n.
    void sendOut(uint8_t n, const uint8_t* data, uint16_t length) {
        if (!outArmed(n)) throw std::logic_error("the device is not ready for a packet");
        EXPECT_LE(length, usb_dpram->ep_buf_ctrl[n].out & USB_BUF_CTRL_LEN_MASK) << "more than the driver has room for";
        EXPECT_TRUE(reportsPackets(n, false)) << "the driver would never hear that the packet arrived";
        uint8_t* buffer = reinterpret_cast<uint8_t*>(usb_dpram) + bufferOffset(n, false);
        if (length) memcpy(buffer, data, length);
        usb_dpram->ep_buf_ctrl[n].out =
            (usb_dpram->ep_buf_ctrl[n].out & ~(USB_BUF_CTRL_LEN_MASK | USB_BUF_CTRL_AVAIL)) | length;
        usb_hw->buf_status = 1u << (n * 2 + 1);
        fireInterrupt(USB_INTS_BUFF_STATUS_BITS);
    }
    void sendOut(uint8_t n, const std::string& s) {
        sendOut(n, reinterpret_cast<const uint8_t*>(s.data()), static_cast<uint16_t>(s.size()));
    }

    /// ---- standard enumeration shortcuts ----
    static constexpr uint8_t K_IN_DEVICE     = 0x80;
    static constexpr uint8_t K_OUT_DEVICE    = 0x00;
    static constexpr uint8_t K_IN_CLASS_ITF  = 0xA1;
    static constexpr uint8_t K_OUT_CLASS_ITF = 0x21;

    std::vector<uint8_t> getDescriptor(uint8_t type, uint8_t index, uint16_t length, uint16_t lang = 0,
                                       std::vector<int>* sizes = nullptr) {
        return controlTransferIn(K_IN_DEVICE, drivers::usb::K_REQUEST_GET_DESCRIPTOR,
                                 static_cast<uint16_t>((type << 8) | index), lang, length, sizes);
    }

    void setAddress(uint8_t address) {
        controlTransferOut(K_OUT_DEVICE, drivers::usb::K_REQUEST_SET_ADDRESS, address, 0);
    }
    void setConfiguration(uint8_t value = 1) {
        controlTransferOut(K_OUT_DEVICE, drivers::usb::K_REQUEST_SET_CONFIGURATION, value, 0);
    }

    /// `endpoint_address` includes the direction bit.
    void clearEndpointHalt(uint8_t endpoint_address) {
        controlTransferOut(0x02, drivers::usb::K_REQUEST_CLEAR_FEATURE, 0, endpoint_address);
    }

    void haltEndpoint(uint8_t endpoint_address) {
        controlTransferOut(0x02, drivers::usb::K_REQUEST_SET_FEATURE, 0, endpoint_address);
    }
    bool endpointReportsHalt(uint8_t endpoint_address) {
        const std::vector<uint8_t> status =
            controlTransferIn(0x82, drivers::usb::K_REQUEST_GET_STATUS, 0, endpoint_address, 2);
        EXPECT_EQ(status.size(), 2u);
        return !status.empty() && (status[0] & 1) != 0;
    }

    /// What a host does when the device is plugged in. A port is connected only after openPort() as well.
    void enumerate() {
        getDescriptor(drivers::usb::K_DESCRIPTOR_TYPE_DEVICE, 0, 64);
        busReset();
        setAddress(5);
        getDescriptor(drivers::usb::K_DESCRIPTOR_TYPE_DEVICE, 0, 18);
        getDescriptor(drivers::usb::K_DESCRIPTOR_TYPE_CONFIGURATION, 0, 255);
        setConfiguration(1);
    }

    /// CDC helpers. `control_interface` is the port's first interface number.
    void setLineCoding(uint8_t control_interface, uint32_t baud, uint8_t data_bits = 8) {
        drivers::usb::cdc::LineCoding lc{baud, 0, 0, data_bits};
        controlTransferOut(K_OUT_CLASS_ITF, drivers::usb::cdc::K_REQUEST_SET_LINE_CODING, 0, control_interface,
                           reinterpret_cast<const uint8_t*>(&lc), sizeof(lc));
    }
    void setControlLineState(uint8_t control_interface, bool dtr, bool rts = true) {
        const uint16_t value = static_cast<uint16_t>((dtr ? 1 : 0) | (rts ? 2 : 0));
        controlTransferOut(K_OUT_CLASS_ITF, drivers::usb::cdc::K_REQUEST_SET_CONTROL_LINE_STATE, value,
                           control_interface);
    }
    /// Open the port the way a terminal or QSerialPort does: line coding, then DTR+RTS.
    void openPort(uint8_t control_interface, uint32_t baud = 115200) {
        setLineCoding(control_interface, baud);
        setControlLineState(control_interface, true, true);
    }

private:
    /// The bits in sie_status behind these interrupts.
    static uint32_t statusFlags(uint32_t interrupts) {
        uint32_t flags = 0;
        if (interrupts & USB_INTS_BUS_RESET_BITS) flags |= USB_SIE_STATUS_BUS_RESET_BITS;
        if (interrupts & USB_INTS_SETUP_REQ_BITS) flags |= USB_SIE_STATUS_SETUP_REC_BITS;
        if (interrupts & USB_INTS_DEV_SUSPEND_BITS) flags |= USB_SIE_STATUS_SUSPENDED_BITS;
        if (interrupts & USB_INTS_DEV_RESUME_FROM_HOST_BITS) flags |= USB_SIE_STATUS_RESUME_BITS;
        if (interrupts & USB_INTS_DEV_CONN_DIS_BITS) flags |= USB_SIE_STATUS_CONNECTED_BITS;
        return flags;
    }

    static uint8_t lo(uint16_t v) { return static_cast<uint8_t>(v & 0xFF); }
    static uint8_t hi(uint16_t v) { return static_cast<uint8_t>(v >> 8); }

    drivers::usb::UsbDevice& device_;
};

#endif  // FAKEHOST_H
