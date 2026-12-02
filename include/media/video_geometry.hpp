#pragma once
#include <cstdint>
#include <optional>
#include <stdexcept>
namespace media {
struct VideoRect {
    unsigned x{},y{},width{},height{};
    bool operator==(const VideoRect&) const = default;
};
struct VideoGeometry {
    unsigned width{},height{};
    VideoRect visible{};
    bool operator==(const VideoGeometry&) const = default;
};
inline VideoGeometry video_geometry(unsigned w,unsigned h,std::optional<VideoRect> aperture={}){
    if(!w||!h||w>8192||h>8192||static_cast<std::uint64_t>(w)*h*4>64ull*1024*1024)
        throw std::runtime_error("Video geometry exceeds policy");
    const auto r=aperture.value_or(VideoRect{0,0,w,h});
    if(!r.width||!r.height||r.x>=w||r.y>=h||r.width>w-r.x||r.height>h-r.y)
        throw std::runtime_error("Video aperture outside decoded surface");
    return {w,h,r};
}
// Output types without an aperture can retain H.264 macroblock padding.
// Only infer a crop from independently declared native dimensions, and
// only for exact dimensions or the next 16-pixel boundary.
inline VideoGeometry video_output_geometry(unsigned w,unsigned h,std::optional<VideoRect> aperture,
    const VideoGeometry& native){
    const auto output=video_geometry(w,h,aperture);
    if(aperture)return output;
    const auto& r=native.visible;
    if(w==r.width&&h==r.height)return output;
    if(w==native.width&&h==native.height)return video_geometry(w,h,r);
    const auto aligned=[](unsigned actual,unsigned visible){
        return actual==visible||actual==((visible+15u)/16u)*16u;
    };
    if(!r.x&&!r.y&&aligned(w,r.width)&&aligned(h,r.height))
        return video_geometry(w,h,r);
    throw std::runtime_error("Unexplained decoded video geometry");
}
class VideoGeometryGuard {
    std::optional<VideoRect> first_;
public:
    void observe(const VideoGeometry& geometry){
        const auto& r=geometry.visible;
        if(first_&&(first_->width!=r.width||first_->height!=r.height))
            throw std::runtime_error("Video visible geometry changed after first picture");
        first_=r;
    }
};
}
