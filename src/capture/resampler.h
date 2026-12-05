#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// Converts BGRA pixels to packed RGB rows.
void convert_bgra_to_rgb(const uint8_t* src, size_t src_pitch, uint8_t* dst, size_t dst_stride, int width,
                         int height);

// Converts a BGRA region to packed RGB, rescaling it with a separable triangle filter (bilinear when
// enlarging, area-weighted when shrinking). Filter weights are cached between calls.
class Resampler {
public:
    void run(const uint8_t* src, size_t src_pitch, int src_w, int src_h, uint8_t* dst, size_t dst_stride,
             int dst_w, int dst_h);

private:
    struct Taps {
        int first = 0;
        int count = 0;
        int offset = 0;
    };
    static void build(int src, int dst, std::vector<Taps>& taps, std::vector<int32_t>& weights);

    int src_w_ = 0, src_h_ = 0, dst_w_ = 0, dst_h_ = 0;
    std::vector<Taps> taps_x_, taps_y_;
    std::vector<int32_t> weights_x_, weights_y_;
    std::vector<uint16_t> rows_; // horizontally filtered rows, 8 fractional bits
};
