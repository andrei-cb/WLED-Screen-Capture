#include "net/ddp.h"

#include <algorithm>
#include <cstring>

namespace ddp {

namespace {
constexpr uint8_t kVersion1 = 0x40;
constexpr uint8_t kPush = 0x01;
constexpr uint8_t kTypeRgb8 = 0x0B; // TTT = 001 (RGB), SSS = 011 (8 bit per channel)
constexpr uint8_t kIdDisplay = 1;
} // namespace

void build_packets(const uint8_t* rgb, size_t channels, uint8_t& sequence, std::vector<uint8_t>& scratch,
                   const std::function<void(const uint8_t*, size_t)>& send)
{
    // Sequence 0 means "not used" to receivers, so cycle through 1..15.
    sequence = static_cast<uint8_t>(sequence % 15 + 1);
    size_t offset = 0;
    do {
        const size_t length = std::min(kMaxChannelsPerPacket, channels - offset);
        const bool last = offset + length >= channels;
        scratch.resize(kHeaderSize + length);
        uint8_t* h = scratch.data();
        h[0] = static_cast<uint8_t>(kVersion1 | (last ? kPush : 0));
        h[1] = sequence;
        h[2] = kTypeRgb8;
        h[3] = kIdDisplay;
        h[4] = static_cast<uint8_t>(offset >> 24);
        h[5] = static_cast<uint8_t>(offset >> 16);
        h[6] = static_cast<uint8_t>(offset >> 8);
        h[7] = static_cast<uint8_t>(offset);
        h[8] = static_cast<uint8_t>(length >> 8);
        h[9] = static_cast<uint8_t>(length);
        if (length)
            std::memcpy(h + kHeaderSize, rgb + offset, length);
        send(scratch.data(), scratch.size());
        offset += length;
    } while (offset < channels);
}

} // namespace ddp
