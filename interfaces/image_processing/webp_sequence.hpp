#pragma once
#include "image_processing/image_sequence.hpp"
#include <webp/demux.h>
#include <climits>
#include <memory>
#include <string_view>

namespace media::sequence {

struct WebpInfo {
    std::uint32_t width{}, height{}, frames{}, loop_count{}, background_argb{};
};

// Native libwebp animation decoding. Frames are fully composited by the
// codec, then promoted losslessly from RGBA8 to integer RGBA16. The original
// transfer function and ICC metadata are not converted or preserved here.
// Run only in a restricted media worker or against trusted test fixtures.
template<class Sink>
WebpInfo decode_webp_animation(std::span<const std::byte> input, Sink&& sink,
                               Limits limits = {}) {
    if (input.size() < 12 || input.size() > limits.max_input_bytes)
        throw std::runtime_error("WebP input exceeds policy");
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(input.data());
    if (std::string_view(reinterpret_cast<const char*>(bytes),4) != "RIFF" ||
        std::string_view(reinterpret_cast<const char*>(bytes+8),4) != "WEBP")
        throw std::runtime_error("Invalid WebP signature");
    std::uint64_t declared = 8;
    for (unsigned i=0; i<4; ++i) declared += static_cast<std::uint64_t>(bytes[4+i]) << (8*i);
    if (declared != input.size()) throw std::runtime_error("WebP RIFF size mismatch");
    const WebPData data{bytes,input.size()};
    WebPDemuxState state{};
    std::unique_ptr<WebPDemuxer,decltype(&WebPDemuxDelete)> demux(
        WebPDemuxPartial(&data,&state),&WebPDemuxDelete);
    if (!demux || state != WEBP_DEMUX_DONE ||
        !(WebPDemuxGetI(demux.get(),WEBP_FF_FORMAT_FLAGS) & ANIMATION_FLAG))
        throw std::runtime_error("Invalid or non-animated WebP");
    const WebpInfo info{
        WebPDemuxGetI(demux.get(),WEBP_FF_CANVAS_WIDTH),
        WebPDemuxGetI(demux.get(),WEBP_FF_CANVAS_HEIGHT),
        WebPDemuxGetI(demux.get(),WEBP_FF_FRAME_COUNT),
        WebPDemuxGetI(demux.get(),WEBP_FF_LOOP_COUNT),
        WebPDemuxGetI(demux.get(),WEBP_FF_BACKGROUND_COLOR)};
    const auto n = pixels(info.width,info.height,limits);
    if (!info.frames || info.frames > limits.max_frames ||
        n > limits.max_total_pixels / info.frames)
        throw std::runtime_error("WebP animation work exceeds policy");
    std::vector<int> durations;
    durations.reserve(info.frames);
    std::vector<Frame> controls;
    controls.reserve(info.frames);
    const auto expand=[](std::uint32_t x) {return static_cast<std::uint16_t>((x&255u)*257u);};
    const Pixel background{expand(info.background_argb>>16),expand(info.background_argb>>8),
        expand(info.background_argb),expand(info.background_argb>>24)};
    std::int64_t total = 0;
    for (std::uint32_t i=0; i<info.frames; ++i) {
        if (i >= static_cast<unsigned>(INT_MAX)) throw std::runtime_error("WebP frame index overflow");
        WebPIterator it{};
        if (!WebPDemuxGetFrame(demux.get(),static_cast<int>(i+1),&it))
            throw std::runtime_error("WebP frame missing");
        const bool valid = it.complete && it.duration >= 0 && it.x_offset >= 0 &&
            it.y_offset >= 0 && it.width > 0 && it.height > 0 &&
            static_cast<std::uint64_t>(it.x_offset)+static_cast<unsigned>(it.width) <= info.width &&
            static_cast<std::uint64_t>(it.y_offset)+static_cast<unsigned>(it.height) <= info.height;
        const int duration = it.duration;
        const Frame control{{static_cast<std::uint32_t>(it.x_offset),static_cast<std::uint32_t>(it.y_offset),
            static_cast<std::uint32_t>(it.width),static_cast<std::uint32_t>(it.height)},
            {static_cast<std::uint32_t>(duration),1000},
            it.blend_method==WEBP_MUX_BLEND?Blend::over:Blend::source,
            it.dispose_method==WEBP_MUX_DISPOSE_BACKGROUND?Disposal::background:Disposal::keep,
            background};
        WebPDemuxReleaseIterator(&it);
        if (!valid) throw std::runtime_error("Invalid WebP frame");
        total += duration;
        if (total > INT_MAX) throw std::runtime_error("WebP timeline exceeds decoder range");
        durations.push_back(duration);
        controls.push_back(control);
    }
    demux.reset();
    WebPAnimDecoderOptions options{};
    if (!WebPAnimDecoderOptionsInit(&options)) throw std::runtime_error("WebP animation ABI mismatch");
    options.color_mode = MODE_RGBA;
    options.use_threads = 0;
    std::unique_ptr<WebPAnimDecoder,decltype(&WebPAnimDecoderDelete)> decoder(
        WebPAnimDecoderNew(&data,&options),&WebPAnimDecoderDelete);
    WebPAnimInfo decoded{};
    if (!decoder || !WebPAnimDecoderGetInfo(decoder.get(),&decoded) ||
        decoded.canvas_width != info.width || decoded.canvas_height != info.height ||
        decoded.frame_count != info.frames || decoded.loop_count != info.loop_count ||
        decoded.bgcolor != info.background_argb)
        throw std::runtime_error("WebP animation metadata mismatch");
    std::vector<Pixel> frame(n);
    int previous = 0;
    for (std::uint32_t i=0; i<info.frames; ++i) {
        std::uint8_t* rgba = nullptr;
        int end = 0;
        if (!WebPAnimDecoderHasMoreFrames(decoder.get()) ||
            !WebPAnimDecoderGetNext(decoder.get(),&rgba,&end) || !rgba ||
            end != previous+durations[i])
            throw std::runtime_error("WebP animation frame or timestamp mismatch");
        for (std::size_t p=0; p<n; ++p) {
            const auto channel = [&](std::size_t c) {
                return static_cast<std::uint16_t>(rgba[p*4+c]*257u);
            };
            frame[p] = {channel(0),channel(1),channel(2),channel(3)};
        }
        // Full canvas is already composited: do not apply blend/disposal again.
        sink(i,controls[i],std::span<const Pixel>(frame));
        previous = end;
    }
    if (WebPAnimDecoderHasMoreFrames(decoder.get()) || previous != total)
        throw std::runtime_error("Incomplete WebP animation");
    return info;
}
} // namespace media::sequence
