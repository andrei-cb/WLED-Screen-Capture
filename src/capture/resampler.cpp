#include "capture/resampler.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr int kWeightBits = 14;
constexpr int kWeightOne = 1 << kWeightBits;

} // namespace

void convert_bgra_to_rgb(const uint8_t* src, size_t src_pitch, uint8_t* dst, size_t dst_stride, int width,
                         int height)
{
    for (int y = 0; y < height; ++y) {
        const uint8_t* s = src + static_cast<size_t>(y) * src_pitch;
        uint8_t* d = dst + static_cast<size_t>(y) * dst_stride;
        for (int x = 0; x < width; ++x, s += 4, d += 3) {
            d[0] = s[2];
            d[1] = s[1];
            d[2] = s[0];
        }
    }
}

void Resampler::build(int src, int dst, std::vector<Taps>& taps, std::vector<int32_t>& weights)
{
    taps.assign(static_cast<size_t>(dst), {});
    weights.clear();
    const double scale = static_cast<double>(src) / dst;
    const double radius = std::max(1.0, scale);
    std::vector<double> raw;
    for (int i = 0; i < dst; ++i) {
        const double center = (i + 0.5) * scale - 0.5;
        int first = std::max(0, static_cast<int>(std::floor(center - radius)) + 1);
        int last = std::min(src - 1, static_cast<int>(std::ceil(center + radius)) - 1);
        if (last < first)
            first = last = std::clamp(static_cast<int>(std::lround(center)), 0, src - 1);

        raw.clear();
        double sum = 0;
        for (int j = first; j <= last; ++j) {
            const double w = std::max(0.0, 1.0 - std::abs(j - center) / radius);
            raw.push_back(w);
            sum += w;
        }
        if (sum <= 0) {
            std::fill(raw.begin(), raw.end(), 0.0);
            raw.front() = sum = 1.0;
        }

        Taps& t = taps[static_cast<size_t>(i)];
        t = {first, last - first + 1, static_cast<int>(weights.size())};
        int total = 0;
        size_t largest = 0;
        for (size_t k = 0; k < raw.size(); ++k) {
            const int w = static_cast<int>(std::lround(raw[k] / sum * kWeightOne));
            weights.push_back(w);
            total += w;
            if (w > weights[t.offset + largest])
                largest = k;
        }
        weights[t.offset + largest] += kWeightOne - total; // weights must sum to exactly 1.0
    }
}

void Resampler::run(const uint8_t* src, size_t src_pitch, int src_w, int src_h, uint8_t* dst, size_t dst_stride,
                    int dst_w, int dst_h)
{
    if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0)
        return;
    if (src_w == dst_w && src_h == dst_h) {
        convert_bgra_to_rgb(src, src_pitch, dst, dst_stride, dst_w, dst_h);
        return;
    }
    if (src_w != src_w_ || dst_w != dst_w_) {
        build(src_w, dst_w, taps_x_, weights_x_);
        src_w_ = src_w;
        dst_w_ = dst_w;
    }
    if (src_h != src_h_ || dst_h != dst_h_) {
        build(src_h, dst_h, taps_y_, weights_y_);
        src_h_ = src_h;
        dst_h_ = dst_h;
    }

    const size_t row_len = static_cast<size_t>(dst_w) * 3;
    rows_.resize(static_cast<size_t>(src_h) * row_len);

    // Horizontal pass: BGRA -> RGB16 (8 fractional bits).
    for (int y = 0; y < src_h; ++y) {
        const uint8_t* s = src + static_cast<size_t>(y) * src_pitch;
        uint16_t* r = rows_.data() + static_cast<size_t>(y) * row_len;
        for (int x = 0; x < dst_w; ++x, r += 3) {
            const Taps& t = taps_x_[static_cast<size_t>(x)];
            const int32_t* w = weights_x_.data() + t.offset;
            const uint8_t* p = s + static_cast<size_t>(t.first) * 4;
            int32_t b = 0, g = 0, red = 0;
            for (int k = 0; k < t.count; ++k, p += 4) {
                b += w[k] * p[0];
                g += w[k] * p[1];
                red += w[k] * p[2];
            }
            r[0] = static_cast<uint16_t>((red + 32) >> 6);
            r[1] = static_cast<uint16_t>((g + 32) >> 6);
            r[2] = static_cast<uint16_t>((b + 32) >> 6);
        }
    }

    // Vertical pass: RGB16 -> RGB8.
    for (int y = 0; y < dst_h; ++y) {
        const Taps& t = taps_y_[static_cast<size_t>(y)];
        const int32_t* w = weights_y_.data() + t.offset;
        const uint16_t* base = rows_.data() + static_cast<size_t>(t.first) * row_len;
        uint8_t* d = dst + static_cast<size_t>(y) * dst_stride;
        for (size_t x = 0; x < row_len; ++x) {
            const uint16_t* p = base + x;
            int32_t acc = 0;
            for (int k = 0; k < t.count; ++k, p += row_len)
                acc += w[k] * *p;
            d[x] = static_cast<uint8_t>(std::min(255, (acc + (1 << 21)) >> 22));
        }
    }
}
