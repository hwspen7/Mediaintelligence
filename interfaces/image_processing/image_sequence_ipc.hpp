#pragma once
#include "execution_runtime/binary_protocol.hpp"
#include "image_processing/bmp_decode.hpp"
#include "image_processing/image_sequence.hpp"
#include <functional>

namespace media::sequence {
inline constexpr std::uint32_t request_kind=6,response_kind=7,managed_request_kind=16;
inline constexpr std::uint32_t protocol_version=2;
inline constexpr std::size_t page_header=68,summary_bytes=44;
enum class FrameColor : std::uint32_t { native=0,assumed_srgb=1,icc_srgb=2,nclx_sdr=3,nclx_pq=4,nclx_hlg=5,exif_srgb=6 };
enum class Kind : std::uint32_t { animation=1,pages=2 };
enum class Codec : std::uint32_t { gif=1,apng=2,webp=3,tiff=4,jxl=5,heif=6 };
enum class Repeat : std::uint32_t { unspecified=0,gif_repeats=1,total_plays=2,webp_loop=3 };
struct PageView {
    std::uint32_t index{},width{},height{};
    Kind kind{};
    Frame control{};
    std::span<const std::byte> rgba16le;
    FrameColor color{};
};
struct Summary {
    Kind kind{};
    Codec codec{};
    std::uint32_t frames{},width{},height{};
    Repeat repeat{};
    std::uint32_t repeat_count{},background_argb{},flags{};
};

inline std::uint32_t pack16(std::uint16_t low,std::uint16_t high) {
    return static_cast<std::uint32_t>(low)|(static_cast<std::uint32_t>(high)<<16);
}
inline std::uint16_t low16(std::uint32_t x) { return static_cast<std::uint16_t>(x&65535u); }
inline std::uint16_t high16(std::uint32_t x) { return static_cast<std::uint16_t>(x>>16); }
inline Pixel pixel_at(std::span<const std::byte> b,std::size_t i) {
    if(i>=b.size()/8)throw std::runtime_error("Sequence pixel index out of range");
    const auto rg=wire_read(b,i*8),ba=wire_read(b,i*8+4);
    return {low16(rg),high16(rg),low16(ba),high16(ba)};
}
inline PageView read_page(std::span<const std::byte> b,Limits limits={}) {
    if(b.size()<page_header||wire_read(b,0)!=protocol_version||wire_read(b,4)!=1)
        throw std::runtime_error("Invalid sequence page schema");
    PageView page;
    page.index=wire_read(b,8);
    page.kind=static_cast<Kind>(wire_read(b,12));
    page.width=wire_read(b,16);page.height=wire_read(b,20);
    auto& f=page.control;
    f.duration={wire_read(b,24),wire_read(b,28)};
    f.rect={wire_read(b,32),wire_read(b,36),wire_read(b,40),wire_read(b,44)};
    f.blend=static_cast<Blend>(wire_read(b,48));
    f.disposal=static_cast<Disposal>(wire_read(b,52));
    const auto rg=wire_read(b,56),ba=wire_read(b,60);
    f.background={low16(rg),high16(rg),low16(ba),high16(ba)};
    const auto n=pixels(page.width,page.height,limits);
    if(page.index>=limits.max_frames||n>(b.size()-page_header)/8||
        n*8!=b.size()-page_header||
        f.rect.x>=page.width||f.rect.y>=page.height||!f.rect.width||!f.rect.height||
        f.rect.width>page.width-f.rect.x||f.rect.height>page.height-f.rect.y||
        (f.blend!=Blend::source&&f.blend!=Blend::over)||
        (f.disposal!=Disposal::keep&&f.disposal!=Disposal::background&&f.disposal!=Disposal::previous))
        throw std::runtime_error("Invalid sequence page fields");
    if(page.kind==Kind::animation) {
        if(!f.duration.denominator)throw std::runtime_error("Missing animation timebase");
    } else if(page.kind==Kind::pages) {
        if(f.duration.numerator||f.duration.denominator||f.rect.x||f.rect.y||
            f.rect.width!=page.width||f.rect.height!=page.height||
            f.blend!=Blend::source||f.disposal!=Disposal::keep||f.background!=Pixel{})
            throw std::runtime_error("Independent page has animation controls");
    } else throw std::runtime_error("Unknown sequence kind");
    const auto color=wire_read(b,64);
    if(color>6)throw std::runtime_error("Invalid sequence color domain");
    page.color=static_cast<FrameColor>(color);
    page.rgba16le=b.subspan(page_header);
    return page;
}
inline std::size_t write_page(std::span<std::byte> target,std::uint32_t index,Kind kind,
    std::uint32_t w,std::uint32_t h,const Frame& f,std::span<const Pixel> rgba,Limits limits={},FrameColor color=FrameColor::native) {
    const auto n=pixels(w,h,limits);
    if(n!=rgba.size()||target.size()<page_header||n>(target.size()-page_header)/8)
        throw std::runtime_error("Sequence page output exceeds mapping");
    const auto size=page_header+n*8;
    auto page=target.first(size);
    const std::array<std::uint32_t,16> fields{protocol_version,1,index,static_cast<std::uint32_t>(kind),
        w,h,f.duration.numerator,f.duration.denominator,f.rect.x,f.rect.y,f.rect.width,f.rect.height,
        static_cast<std::uint32_t>(f.blend),static_cast<std::uint32_t>(f.disposal),
        pack16(f.background.r,f.background.g),pack16(f.background.b,f.background.a)};
    for(std::size_t i=0;i<fields.size();++i)wire_write(page,i*4,fields[i]);
    wire_write(page,64,static_cast<std::uint32_t>(color));
    for(std::size_t i=0;i<n;++i) {
        const auto p=rgba[i];
        wire_write(page,page_header+i*8,pack16(p.r,p.g));
        wire_write(page,page_header+i*8+4,pack16(p.b,p.a));
    }
    static_cast<void>(read_page(page,limits));
    return size;
}
inline Summary read_summary(std::span<const std::byte> b,Limits limits={}) {
    if(b.size()!=summary_bytes||wire_read(b,0)!=protocol_version||wire_read(b,4)!=2)
        throw std::runtime_error("Invalid sequence completion schema");
    Summary s{static_cast<Kind>(wire_read(b,8)),static_cast<Codec>(wire_read(b,12)),
        wire_read(b,16),wire_read(b,20),wire_read(b,24),static_cast<Repeat>(wire_read(b,28)),
        wire_read(b,32),wire_read(b,36),wire_read(b,40)};
    if(!s.frames||s.frames>limits.max_frames||
        (s.repeat!=Repeat::unspecified&&s.repeat!=Repeat::gif_repeats&&
         s.repeat!=Repeat::total_plays&&s.repeat!=Repeat::webp_loop)||
        (s.repeat==Repeat::unspecified&&s.repeat_count)||
        (s.codec!=Codec::gif&&s.codec!=Codec::apng&&s.codec!=Codec::webp&&
         s.codec!=Codec::tiff&&s.codec!=Codec::jxl&&s.codec!=Codec::heif))
        throw std::runtime_error("Invalid sequence completion fields");
    if(s.kind==Kind::pages) {
        if(s.codec!=Codec::tiff||s.width||s.height||s.repeat!=Repeat::unspecified||
            s.background_argb||s.flags)
            throw std::runtime_error("Invalid independent page summary");
    } else if(s.kind==Kind::animation) {
        const auto n=pixels(s.width,s.height,limits);
        if(n>limits.max_total_pixels/s.frames||s.codec==Codec::tiff||
            (s.codec==Codec::gif&&s.repeat!=Repeat::unspecified&&s.repeat!=Repeat::gif_repeats)||
            (s.codec==Codec::apng&&s.repeat!=Repeat::total_plays)||
            (s.codec==Codec::webp&&s.repeat!=Repeat::webp_loop)||
            (s.codec!=Codec::webp&&s.background_argb)||
            (s.codec==Codec::apng?s.flags>1:s.flags!=0))
            throw std::runtime_error("Invalid animation summary");
    } else throw std::runtime_error("Unknown sequence completion kind");
    return s;
}
inline std::size_t write_summary(std::span<std::byte> target,const Summary& s,Limits limits={}) {
    if(target.size()<summary_bytes)throw std::runtime_error("Sequence summary exceeds mapping");
    const std::array<std::uint32_t,11> fields{protocol_version,2,static_cast<std::uint32_t>(s.kind),
        static_cast<std::uint32_t>(s.codec),s.frames,s.width,s.height,static_cast<std::uint32_t>(s.repeat),
        s.repeat_count,s.background_argb,s.flags};
    for(std::size_t i=0;i<fields.size();++i)wire_write(target,i*4,fields[i]);
    static_cast<void>(read_summary(target.first(summary_bytes),limits));
    return summary_bytes;
}

// Pages are provisional, and views expire when the callback returns.
// Callers must discard all derived results unless this returns successfully.
// The executable identity, source mapping, AppContainer token and job limits
// use the existing decoder containment path. No direct host codec execution.
[[nodiscard]] Summary visit_in_worker(const std::filesystem::path& executable,
    const ArtifactExpectation& expected,const std::filesystem::path& workspace,
    std::span<const std::byte> input,const std::function<void(const PageView&)>& sink,
    std::size_t page_limit=bmp_ipc_limit,WorkerLimits limits={},std::stop_token stop={},bool managed=false);
} // namespace media::sequence
