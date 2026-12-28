#pragma once

#include <cstddef>
#include <cstdint>

namespace serial_communication_framework {

/// Sent in the header of every response. Tells only whether the slave could run the command: what the command itself
/// resulted in is part of the response data, and up to the application.
enum class ResponseStatus : uint8_t {
    ok                     = 0x00,
    unknown_operation_code = 0x01,
    protocol_mismatch      = 0x02,  // master and slave have different versions of the command's structs
    malformed_request      = 0x03,  // slave could not deserialize master's request payload
};

/// Why the master did not get a usable response
enum class CommunicationError : uint8_t {
    timed_out,
    corrupted_response,  // crc matching failed
    malformed_response,  // master could not deserialize slave's response

    // The slave answered, but did not run the command. See ResponseStatus
    unknown_operation_code,
    protocol_mismatch,
    malformed_request,
};

struct PacketCounters {
    uint64_t received  = 0;
    uint64_t corrupted = 0;
    uint64_t valid     = 0;
};

// A request whose header crc failed carries no trustworthy receiver id, so it can only ever be counted
// in all_requests. Every request that gets past the header check can be attributed, including one whose
// payload turns out to be corrupt.
struct SlaveCommunicationStatistics {
    PacketCounters all_requests;              // every request seen on the bus
    PacketCounters requests_for_this_device;  // the subset this device could tell were its own

    // Requests this device handled whose answer was only ready after the slave side timeout. The answer
    // is dropped instead of sent late, leaving the master to run to its own timeout.
    uint64_t dropped_late_answers = 0;
};

// Every response the master receives answers a request it sent, so there is nothing to attribute.
struct MasterCommunicationStatistics {
    PacketCounters responses;

    // Requests that got no complete response before the master side timeout expired.
    uint64_t timed_out_requests = 0;
};

// TODO if band with estimation is added calculate the timeouts based on how long message should take to send + handling
// time
// Slave's timeout must always be less than masters timeout, otherwise there is a possibility that master timeouts
// and slave answers after the master has timeout which messes up whole communication
constexpr size_t K_MASTER_TIMEOUT_MS = 100;
constexpr size_t K_SLAVE_TIMEOUT_MS  = K_MASTER_TIMEOUT_MS / 2;

}  // namespace serial_communication_framework
