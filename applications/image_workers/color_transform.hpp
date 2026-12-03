#pragma once
#include <wincodec.h>
#include <lcms2.h>
#include <array>
#include <memory>
#include <span>
#include <cstddef>
namespace media_worker {
class LinearColorTransform{
    cmsHTRANSFORM transform_{};
public:
    explicit LinearColorTransform(std::span<const std::byte> profile);
    ~LinearColorTransform();
    LinearColorTransform(const LinearColorTransform&)=delete;
    LinearColorTransform& operator=(const LinearColorTransform&)=delete;
    void apply(std::array<double,4>& values)const;
};
std::unique_ptr<LinearColorTransform> make_wic_color_transform(IWICBitmapFrameDecode* frame);
unsigned wic_orientation(IWICBitmapFrameDecode* frame);
}
