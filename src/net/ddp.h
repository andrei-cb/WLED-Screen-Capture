#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

// Distributed Display Protocol (http://www.3waylabs.com/ddp/), the streaming protocol WLED prefers
// (UDP port 4048, no LED count limit).
namespace ddp {

constexpr uint16_t kPort = 4048;
constexpr size_t kHeaderSize = 10;
constexpr size_t kMaxChannelsPerPacket = 480 * 3;

// Splits RGB24 data into DDP packets and calls `send` for each one. The PUSH flag is set on the last
// packet only, so the device shows the frame once it is complete. `sequence` (1..15) is advanced.
void build_packets(const uint8_t* rgb, size_t channels, uint8_t& sequence, std::vector<uint8_t>& scratch,
                   const std::function<void(const uint8_t*, size_t)>& send);

} // namespace ddp
