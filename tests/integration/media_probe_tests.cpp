#include "storage_engine/media_probe.hpp"
#include <iostream>
#include <stdexcept>
#include <random>
#include <vector>

namespace {
using media::ImageFormat;
using media::ProbeStatus;
void require(bool ok,const char* message) {
    if (!ok) throw std::runtime_error(message);
}
std::vector<std::byte> bytes(std::initializer_list<unsigned> data) {
    std::vector<std::byte> out;
    for (const auto v:data) out.push_back(static_cast<std::byte>(v));
    return out;
}
void recognized(const std::vector<std::byte>& data, ImageFormat format,
                std::uint32_t w,std::uint32_t h) {
    const auto result=media::probe_image_header(data);
    require(result.format==format && result.status==ProbeStatus::header_recognized &&
            result.width==w && result.height==h,"Header dimensions mismatch");
    const auto limited=media::probe_image_header(data,{1,1});
    require(limited.status==ProbeStatus::resource_limit,"Pixel limit ignored");
    for (std::size_t i=0;i<data.size();++i) {
        const auto truncated=media::probe_image_header(std::span(data).first(i));
        require(truncated.status!=ProbeStatus::header_recognized,"Truncated header accepted");
    }
}
}
int main() {
    try {
        const auto png=bytes({137,80,78,71,13,10,26,10,0,0,0,13,73,72,68,82,
            0,0,0,2,0,0,0,3,8,2,0,0,0,54,136,73,214});
        recognized(png,ImageFormat::png,2,3);
        auto corrupt=png;
        corrupt[19]=std::byte{7};
        require(media::probe_image_header(corrupt).status==ProbeStatus::malformed,"PNG CRC ignored");
        const auto jpeg=bytes({255,216,255,224,0,2,255,192,0,11,8,0,3,0,2,1,1,0x11,0});
        recognized(jpeg,ImageFormat::jpeg,2,3);
        const auto gif=bytes({71,73,70,56,57,97,2,0,3,0,0,0,0});
        recognized(gif,ImageFormat::gif,2,3);
        const auto bmp=bytes({66,77,26,0,0,0,0,0,0,0,26,0,0,0,12,0,0,0,2,0,3,0,1,0,24,0});
        recognized(bmp,ImageFormat::bmp,2,3);
        const auto webp=bytes({82,73,70,70,22,0,0,0,87,69,66,80,86,80,56,88,10,0,0,0,
            0,0,0,0,1,0,0,2,0,0});
        recognized(webp,ImageFormat::webp,2,3);
        require(media::probe_image_header(bytes({255,216,255,192,0,1})).status==ProbeStatus::malformed,
                "Invalid JPEG length accepted");
        auto huge=gif;
        huge[6]=huge[7]=huge[8]=huge[9]=std::byte{255};
        require(media::probe_image_header(huge).status==ProbeStatus::resource_limit,
                "Oversized image accepted");
        std::mt19937 random(1729);
        for (int i=0;i<10000;++i) {
            std::vector<std::byte> input(static_cast<std::size_t>(random()%1024));
            for (auto& b:input) b=static_cast<std::byte>(random()&255u);
            if (input.size()>=8 && i%3==0) {
                input[0]=std::byte{255}; input[1]=std::byte{216};
            }
            static_cast<void>(media::probe_image_header(input));
        }
        std::cout<<"Bounded image header probe tests passed.\n";
        return 0;
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n';return 1; }
}
