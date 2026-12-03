#pragma once
#include "video_stream.hpp"
#include "video_processing/video_rgb_surface.hpp"
#include <functional>
namespace media_worker {
// Software SDR8 frame visitor. Timestamps are relative to the first decoded
// picture in 100 ns units. Selection precedes expensive pixel conversion.
void visit_extended_video(const std::shared_ptr<FileSource>& source,
    const std::function<bool(std::int64_t,const media::VideoGeometry&)>& select,
    const std::function<void(const media::VideoRgbSurface&,const media::VideoGeometry&)>& emit);
}
