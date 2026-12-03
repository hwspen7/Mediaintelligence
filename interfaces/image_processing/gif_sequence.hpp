#pragma once
#include "image_processing/image_sequence.hpp"
#include <array>
#include <memory>
#include <string_view>

namespace media::sequence {
namespace gif_detail {
class Reader {
    std::span<const std::byte> data_;
    std::size_t pos_{};
public:
    explicit Reader(std::span<const std::byte> data) : data_(data) {}
    std::uint8_t byte() {
        if (pos_ == data_.size()) throw std::runtime_error("Truncated GIF");
        return std::to_integer<std::uint8_t>(data_[pos_++]);
    }
    std::uint32_t word() {
        const std::uint32_t low = byte();
        return low | (static_cast<std::uint32_t>(byte()) << 8);
    }
    bool end() const { return pos_ == data_.size(); }
    std::vector<std::uint8_t> blocks() {
        std::vector<std::uint8_t> result;
        for (auto n = byte(); n; n = byte()) {
            if (n > data_.size() - pos_) throw std::runtime_error("Truncated GIF block");
            for (unsigned i = 0; i < n; ++i) result.push_back(byte());
        }
        return result;
    }
};
inline std::vector<Pixel> palette(Reader& r, unsigned size) {
    std::vector<Pixel> result;
    result.reserve(size);
    for (unsigned i = 0; i < size; ++i) {
        const auto red = static_cast<std::uint16_t>(r.byte() * 257u);
        const auto green = static_cast<std::uint16_t>(r.byte() * 257u);
        const auto blue = static_cast<std::uint16_t>(r.byte() * 257u);
        result.push_back({red, green, blue, 65535});
    }
    return result;
}
inline std::vector<std::uint8_t> lzw(std::span<const std::uint8_t> data,
                                     unsigned minimum, std::size_t expected) {
    if (minimum < 2 || minimum > 8) throw std::runtime_error("Invalid GIF LZW size");
    const unsigned clear = 1u << minimum, end = clear + 1;
    unsigned next = end + 1, width = minimum + 1, old = 4096;
    std::array<std::uint16_t,4096> prefix{};
    std::array<std::uint8_t,4096> suffix{}, stack{};
    std::vector<std::uint8_t> result;
    result.reserve(expected);
    std::uint64_t bit = 0;
    const auto total_bits = static_cast<std::uint64_t>(data.size()) * 8;
    bool first_code = true;
    while (bit + width <= total_bits) {
        unsigned code = 0;
        for (unsigned i = 0; i < width; ++i, ++bit)
            code |= ((static_cast<unsigned>(data[static_cast<std::size_t>(bit / 8)]) >>
                      static_cast<unsigned>(bit % 8)) & 1u) << i;
        if (first_code && code != clear) throw std::runtime_error("Missing GIF LZW initial clear");
        first_code = false;
        if (code == clear) { next = end + 1; width = minimum + 1; old = 4096; continue; }
        if (code == end) {
            if (result.size() != expected) throw std::runtime_error("GIF pixel count mismatch");
            return result;
        }
        if (code > next || code >= 4096 || (old == 4096 && code >= clear))
            throw std::runtime_error("Invalid GIF LZW code");
        const bool special = code == next;
        unsigned current = special ? old : code;
        std::size_t depth = 0;
        while (current >= clear) {
            if (current <= end || current >= next || depth >= stack.size() ||
                prefix[current] >= current)
                throw std::runtime_error("Invalid GIF LZW dictionary");
            stack[depth++] = suffix[current];
            current = prefix[current];
        }
        const auto first = static_cast<std::uint8_t>(current);
        const auto needed = depth + 1 + static_cast<std::size_t>(special);
        if (needed > expected - result.size()) throw std::runtime_error("GIF LZW output overflow");
        result.push_back(first);
        while (depth) result.push_back(stack[--depth]);
        if (special) result.push_back(first);
        if (old != 4096 && next < 4096) {
            prefix[next] = static_cast<std::uint16_t>(old);
            suffix[next] = first;
            ++next;
            if (next == (1u << width) && width < 12) ++width;
        }
        old = code;
    }
    throw std::runtime_error("Missing GIF LZW end code");
}
} // namespace gif_detail

struct GifInfo {
    std::uint32_t width{}, height{}, frames{};
    // Netscape raw repeat field: zero denotes indefinite repetition.
    // A missing loop extension is distinct from an explicit zero.
    bool has_repeat{};
    std::uint32_t repeat{};
};

// Decode a complete GIF stream with bounded input, geometry, frame count and
// cumulative compositing work. Pixels are provisionally emitted in order.
// Callers must commit results only after the trailer and all frames validate.
// The logical background is transparent when the active transparent index
// equals the global background index, otherwise the global palette color.
template<class Sink>
GifInfo decode_gif(std::span<const std::byte> input, Sink&& sink, Limits limits = {}) {
    if (input.size() > limits.max_input_bytes) throw std::runtime_error("GIF input exceeds policy");
    gif_detail::Reader r(input);
    std::array<char,6> signature{};
    for (auto& ch : signature) ch = static_cast<char>(r.byte());
    const std::string_view sig(signature.data(), signature.size());
    if (sig != "GIF87a" && sig != "GIF89a") throw std::runtime_error("Invalid GIF signature");
    GifInfo info;
    info.width = r.word(); info.height = r.word();
    const auto canvas_n = pixels(info.width, info.height, limits);
    const auto flags = r.byte(), background = r.byte();
    static_cast<void>(r.byte()); // Pixel aspect ratio is not applied to sample geometry.
    std::vector<Pixel> global;
    if (flags & 128u) global = gif_detail::palette(r, 2u << (flags & 7u));
    if (!global.empty() && background >= global.size()) throw std::runtime_error("Invalid GIF background");
    struct Control { bool present{}, transparent{}; unsigned index{}, disposal{}, delay{}; } gce;
    std::unique_ptr<Compositor> compositor;
    std::uint64_t work = 0;
    for (;;) {
        const auto marker = r.byte();
        if (marker == 0x3b) {
            if (!info.frames || gce.present || !r.end()) throw std::runtime_error("Invalid GIF trailer");
            return info;
        }
        if (marker == 0x21) {
            const auto label = r.byte();
            if (label == 0xf9) {
                if (gce.present || r.byte() != 4) throw std::runtime_error("Invalid GIF graphic control");
                const auto control = r.byte();
                gce = {true, (control & 1u) != 0, 0, (control >> 2u) & 7u, r.word()};
                gce.index = r.byte();
                if (gce.disposal > 3 || (control & 0xe0u) || r.byte() != 0)
                    throw std::runtime_error("Unsupported GIF graphic control");
            } else if (label == 0xff) {
                const auto n = r.byte();
                if (n != 11) throw std::runtime_error("Invalid GIF application extension");
                std::array<char,11> app{};
                for (auto& ch : app) ch = static_cast<char>(r.byte());
                const auto data = r.blocks();
                const std::string_view name(app.data(), app.size());
                if (name == "NETSCAPE2.0" || name == "ANIMEXTS1.0") {
                    if (info.has_repeat || data.size() != 3 || data[0] != 1)
                        throw std::runtime_error("Invalid GIF repeat extension");
                    info.has_repeat = true;
                    info.repeat = static_cast<unsigned>(data[1]) |
                                  (static_cast<unsigned>(data[2]) << 8u);
                }
            } else if (label == 0x01) {
                throw std::runtime_error("GIF plain text rendering not supported");
            } else {
                static_cast<void>(r.blocks());
            }
            continue;
        }
        if (marker != 0x2c) throw std::runtime_error("Invalid GIF block marker");
        const Rect rect{r.word(), r.word(), r.word(), r.word()};
        const auto n = pixels(rect.width, rect.height, limits);
        if (rect.x >= info.width || rect.y >= info.height ||
            rect.width > info.width - rect.x || rect.height > info.height - rect.y ||
            info.frames >= limits.max_frames || work > limits.max_total_pixels ||
            canvas_n > limits.max_total_pixels - work)
            throw std::runtime_error("GIF frame exceeds policy");
        const auto packed = r.byte();
        if (packed & 0x18u) throw std::runtime_error("Invalid GIF image flags");
        const auto local = (packed & 128u) ?
            gif_detail::palette(r, 2u << (packed & 7u)) : std::vector<Pixel>{};
        const auto& colors = local.empty() ? global : local;
        if (colors.empty() || (gce.transparent && gce.index >= colors.size()))
            throw std::runtime_error("Invalid GIF palette");
        const unsigned minimum = r.byte();
        const auto indices = gif_detail::lzw(r.blocks(), minimum, n);
        std::vector<Pixel> patch(n);
        std::size_t index = 0;
        const auto row = [&](std::uint32_t y) {
            for (std::uint32_t x = 0; x < rect.width; ++x) {
                const auto color = indices[index++];
                if (color >= colors.size()) throw std::runtime_error("GIF palette index out of bounds");
                patch[static_cast<std::size_t>(y) * rect.width + x] =
                    gce.transparent && color == gce.index ? Pixel{} : colors[color];
            }
        };
        if (packed & 64u) {
            constexpr std::array<unsigned,4> starts{0,4,2,1}, steps{8,8,4,2};
            for (std::size_t pass = 0; pass < starts.size(); ++pass)
                for (auto y = starts[pass]; y < rect.height; y += steps[pass]) row(y);
        } else for (std::uint32_t y = 0; y < rect.height; ++y) row(y);
        const Pixel bg = global.empty() || (gce.transparent && gce.index == background) ?
            Pixel{} : global[background];
        if (!compositor) compositor = std::make_unique<Compositor>(info.width, info.height, bg, limits);
        const Frame frame{rect, {gce.delay,100}, Blend::over,
            gce.disposal == 2 ? Disposal::background :
            gce.disposal == 3 ? Disposal::previous : Disposal::keep, bg};
        compositor->push(frame, patch, sink);
        work += canvas_n;
        ++info.frames;
        gce = {};
    }
}
} // namespace media::sequence
