#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Hand-rolled encoder/decoder for the few hyperionnet FlatBuffers messages we need (see Hyperion's
// flatbuffer/hyperion_request.fbs and hyperion_reply.fbs). Every message on the wire is prefixed with
// its size as a 32-bit big-endian integer.
namespace proto {

// Prepares `message` as Request{Image{RawImage}} for a width x height RGB24 frame and returns the
// offset of the pixel data inside it. The header only depends on the size, so it is written once and
// the pixels are overwritten for every frame.
size_t prepare_image_message(std::vector<uint8_t>& message, int width, int height, int duration_ms);

std::vector<uint8_t> register_message(std::string_view origin, int priority);
std::vector<uint8_t> clear_message(int priority);

struct Reply {
    std::string error;
    int video = -1;
    int registered = -1;
};

// Parses a Reply flatbuffer (without the size prefix). Returns false on malformed input.
bool parse_reply(const uint8_t* data, size_t size, Reply& reply);

} // namespace proto
