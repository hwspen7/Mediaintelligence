#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

namespace media::sequence {

// Straight, unassociated integer RGBA in a caller-selected common color space.
// No implicit transfer-function conversion, tone mapping or precision claim.
struct Pixel {
    std::uint16_t r{}, g{}, b{}, a{};
    bool operator==(const Pixel&) const = default;
};

struct Limits {
    std::uint32_t max_dimension{8192};
    std::uint64_t max_canvas_pixels{16ull * 1024 * 1024};
    std::uint64_t max_total_pixels{128ull * 1024 * 1024};
    std::uint32_t max_frames{4096};
    std::uint64_t max_input_bytes{128ull * 1024 * 1024};
};
struct Rect { std::uint32_t x{}, y{}, width{}, height{}; };
struct Duration { std::uint32_t numerator{}, denominator{1}; };
enum class Blend { source, over };
enum class Disposal { keep, background, previous };
struct Frame {
    Rect rect;
    Duration duration;
    Blend blend{Blend::source};
    Disposal disposal{Disposal::keep};
    Pixel background{};
};
inline std::size_t pixels(std::uint32_t w, std::uint32_t h, const Limits& limits) {
    const auto n = static_cast<std::uint64_t>(w) * h;
    if (!w || !h || w > limits.max_dimension || h > limits.max_dimension ||
        n > limits.max_canvas_pixels ||
        n > std::numeric_limits<std::size_t>::max() / sizeof(Pixel))
        throw std::runtime_error("Sequence dimensions exceed policy");
    return static_cast<std::size_t>(n);
}
inline Pixel over(Pixel src, Pixel dst) {
    constexpr std::uint64_t m = 65535;
    if (!src.a) return dst;
    if (src.a == m || !dst.a) return src;
    const std::uint64_t s = src.a, d = dst.a;
    const auto a = s * m + d * (m - s);
    const auto channel = [&](std::uint16_t sc, std::uint16_t dc) {
        return static_cast<std::uint16_t>(
            (static_cast<std::uint64_t>(sc) * s * m +
             static_cast<std::uint64_t>(dc) * d * (m - s) + a / 2) / a);
    };
    return {channel(src.r, dst.r), channel(src.g, dst.g), channel(src.b, dst.b),
            static_cast<std::uint16_t>((a + m / 2) / m)};
}

// A callback receives one composited frame at a time; its span is valid only
// during the call. Disposal happens after publication. On callback failure the
// compositor is poisoned and must not be reused. The caller must discard any
// provisional evidence if decoding the complete stream fails.
class Compositor {
    Limits limits_;
    std::uint32_t width_, height_, count_{};
    std::uint64_t work_{};
    bool busy_{}, failed_{};
    std::vector<Pixel> canvas_;
public:
    Compositor(std::uint32_t w, std::uint32_t h, Pixel background, Limits limits = {})
        : limits_(limits), width_(w), height_(h),
          canvas_(pixels(w, h, limits), background) {}
    Compositor(const Compositor&) = delete;
    Compositor& operator=(const Compositor&) = delete;
    template<class Sink>
    void push(const Frame& f, std::span<const Pixel> source, Sink&& sink) {
        if (busy_ || failed_) throw std::runtime_error("Sequence compositor unavailable");
        const auto r = f.rect;
        if (!r.width || !r.height || r.x >= width_ || r.y >= height_ ||
            r.width > width_ - r.x || r.height > height_ - r.y ||
            !f.duration.denominator ||
            (f.blend != Blend::source && f.blend != Blend::over) ||
            (f.disposal != Disposal::keep && f.disposal != Disposal::background &&
             f.disposal != Disposal::previous))
            throw std::runtime_error("Invalid frame control");
        const auto n = pixels(r.width, r.height, limits_);
        const auto cost = static_cast<std::uint64_t>(canvas_.size());
        if (source.size() != n || count_ >= limits_.max_frames ||
            work_ > limits_.max_total_pixels || cost > limits_.max_total_pixels - work_)
            throw std::runtime_error("Sequence work exceeds policy");
        busy_ = true;
        try {
            std::vector<Pixel> saved;
            if (f.disposal == Disposal::previous) saved.resize(n);
            for (std::uint32_t y = 0; y < r.height; ++y) {
                const auto offset = static_cast<std::size_t>(r.y + y) * width_ + r.x;
                const auto row = static_cast<std::size_t>(y) * r.width;
                for (std::uint32_t x = 0; x < r.width; ++x) {
                    auto& dst = canvas_[offset + x];
                    if (!saved.empty()) saved[row + x] = dst;
                    dst = f.blend == Blend::source ? source[row + x] : over(source[row + x], dst);
                }
            }
            sink(count_, f, std::span<const Pixel>(canvas_));
            if (f.disposal != Disposal::keep) {
                for (std::uint32_t y = 0; y < r.height; ++y) {
                    const auto offset = static_cast<std::size_t>(r.y + y) * width_ + r.x;
                    const auto row = static_cast<std::size_t>(y) * r.width;
                    for (std::uint32_t x = 0; x < r.width; ++x)
                        canvas_[offset + x] = saved.empty() ? f.background : saved[row + x];
                }
            }
            work_ += cost;
            ++count_;
            busy_ = false;
        } catch (...) {
            failed_ = true;
            busy_ = false;
            throw;
        }
    }
    [[nodiscard]] std::uint32_t count() const noexcept { return count_; }
};

// Independent pages intentionally have no animation canvas or duration.
class PageBudget {
    Limits limits_;
    std::uint32_t count_{};
    std::uint64_t work_{};
public:
    explicit PageBudget(Limits limits = {}) : limits_(limits) {}
    std::size_t accept(std::uint32_t w, std::uint32_t h) {
        const auto n = pixels(w, h, limits_);
        if (count_ >= limits_.max_frames || work_ > limits_.max_total_pixels ||
            n > limits_.max_total_pixels - work_)
            throw std::runtime_error("Page sequence exceeds policy");
        work_ += n;
        ++count_;
        return n;
    }
};
} // namespace media::sequence
