#include "net/hyperion_proto.h"

#include <cstring>

// FlatBuffers allow tables, vtables and vectors in any order as long as offsets are valid and aligned,
// so messages are laid out front to back with the (large) pixel vector last:
//
//   root offset | vtable + table per object | ... | pixel vector
//
// A table starts with an int32 that points back to its vtable (vtable = table - value); a vtable lists
// its own size, the table size and one uint16 offset per field. Union fields occupy two slots: the
// type byte (id n) and the offset (id n + 1).
namespace proto {
namespace {

enum Command : uint8_t { kColor = 1, kImage = 2, kClear = 3, kRegister = 4 };
enum ImageType : uint8_t { kRawImage = 1 };

void put16(uint8_t* p, uint16_t v) { std::memcpy(p, &v, 2); }
void put32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }
void put_be32(uint8_t* p, uint32_t v)
{
    p[0] = static_cast<uint8_t>(v >> 24);
    p[1] = static_cast<uint8_t>(v >> 16);
    p[2] = static_cast<uint8_t>(v >> 8);
    p[3] = static_cast<uint8_t>(v);
}

uint16_t get16(const uint8_t* p)
{
    uint16_t v;
    std::memcpy(&v, p, 2);
    return v;
}
uint32_t get32(const uint8_t* p)
{
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

// Request { command_type: ubyte (id 0), command: offset (id 1) } at offset 12, vtable at 4.
// The command table must start at offset 32 (Register/Clear) or 36 (Image).
void write_request(uint8_t* fb, Command command, uint32_t command_table)
{
    put32(fb + 0, 12); // root -> Request table
    put16(fb + 4, 8);  // vtable size
    put16(fb + 6, 9);  // table size
    put16(fb + 8, 8);  // command_type at +8
    put16(fb + 10, 4); // command at +4
    put32(fb + 12, 12 - 4);
    put32(fb + 16, command_table - 16);
    fb[20] = command;
}

} // namespace

size_t prepare_image_message(std::vector<uint8_t>& message, int width, int height, int duration_ms)
{
    constexpr size_t kHeader = 84; // flatbuffer bytes before the pixel data
    const size_t pixels = static_cast<size_t>(width) * height * 3;
    message.assign(4 + kHeader + pixels, 0);
    put_be32(message.data(), static_cast<uint32_t>(kHeader + pixels));
    uint8_t* fb = message.data() + 4;

    write_request(fb, kImage, 36);

    // Image { data_type: ubyte (id 0), data: offset (id 1), duration: int (id 2) }: vtable 24, table 36
    put16(fb + 24, 10);
    put16(fb + 26, 13);
    put16(fb + 28, 12);
    put16(fb + 30, 4);
    put16(fb + 32, 8);
    put32(fb + 36, 36 - 24);
    put32(fb + 40, 64 - 40);
    put32(fb + 44, static_cast<uint32_t>(duration_ms));
    fb[48] = kRawImage;

    // RawImage { data: [ubyte] (id 0), width: int (id 1), height: int (id 2) }: vtable 52, table 64
    put16(fb + 52, 10);
    put16(fb + 54, 16);
    put16(fb + 56, 4);
    put16(fb + 58, 8);
    put16(fb + 60, 12);
    put32(fb + 64, 64 - 52);
    put32(fb + 68, 80 - 68);
    put32(fb + 72, static_cast<uint32_t>(width));
    put32(fb + 76, static_cast<uint32_t>(height));

    put32(fb + 80, static_cast<uint32_t>(pixels)); // vector length, data follows at 84
    return 4 + kHeader;
}

std::vector<uint8_t> register_message(std::string_view origin, int priority)
{
    // Register { origin: string (id 0), priority: int (id 1) }: vtable 24, table 32, string 44
    const size_t string_end = 48 + origin.size() + 1; // includes the NUL terminator
    const size_t size = (string_end + 3) & ~size_t{3};
    std::vector<uint8_t> message(4 + size, 0);
    put_be32(message.data(), static_cast<uint32_t>(size));
    uint8_t* fb = message.data() + 4;

    write_request(fb, kRegister, 32);
    put16(fb + 24, 8);
    put16(fb + 26, 12);
    put16(fb + 28, 4);
    put16(fb + 30, 8);
    put32(fb + 32, 32 - 24);
    put32(fb + 36, 44 - 36);
    put32(fb + 40, static_cast<uint32_t>(priority));
    put32(fb + 44, static_cast<uint32_t>(origin.size()));
    std::memcpy(fb + 48, origin.data(), origin.size());
    return message;
}

std::vector<uint8_t> clear_message(int priority)
{
    // Clear { priority: int (id 0) }: vtable 24, table 32
    constexpr size_t size = 40;
    std::vector<uint8_t> message(4 + size, 0);
    put_be32(message.data(), size);
    uint8_t* fb = message.data() + 4;

    write_request(fb, kClear, 32);
    put16(fb + 24, 6);
    put16(fb + 26, 8);
    put16(fb + 28, 4);
    put32(fb + 32, 32 - 24);
    put32(fb + 36, static_cast<uint32_t>(priority));
    return message;
}

bool parse_reply(const uint8_t* data, size_t size, Reply& reply)
{
    // Reply { error: string (id 0), video: int = -1 (id 1), registered: int = -1 (id 2) }
    reply = {};
    if (size < 8)
        return false;
    const size_t table = get32(data);
    if (table + 4 > size)
        return false;
    const auto back = static_cast<int32_t>(get32(data + table));
    const int64_t vtable = static_cast<int64_t>(table) - back;
    if (vtable < 0 || static_cast<size_t>(vtable) + 4 > size)
        return false;
    const uint16_t vtable_size = get16(data + vtable);
    if (static_cast<size_t>(vtable) + vtable_size > size)
        return false;

    auto field = [&](int id) -> size_t {
        const size_t slot = 4 + static_cast<size_t>(id) * 2;
        if (slot + 2 > vtable_size)
            return 0;
        const uint16_t offset = get16(data + vtable + slot);
        return offset && table + offset + 4 <= size ? table + offset : 0;
    };

    if (const size_t at = field(0)) {
        const size_t str = at + get32(data + at);
        if (str + 4 > size)
            return false;
        const size_t length = get32(data + str);
        if (str + 4 + length > size)
            return false;
        reply.error.assign(reinterpret_cast<const char*>(data + str + 4), length);
    }
    if (const size_t at = field(1))
        reply.video = static_cast<int32_t>(get32(data + at));
    if (const size_t at = field(2))
        reply.registered = static_cast<int32_t>(get32(data + at));
    return true;
}

} // namespace proto
