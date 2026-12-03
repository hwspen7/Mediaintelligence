#include "image_processing/webp_sequence.hpp"
#include <array>
#include <iostream>

int main() {
    using namespace media::sequence;
    try {
        // Lossless WebP animation generated from three solid 2x2 images:
        // red, green and blue; 70, 30 and 110 ms; loop count 2.
        constexpr std::array<std::uint8_t,188> bytes{
            82,73,70,70,180,0,0,0,87,69,66,80,86,80,56,88,10,0,0,0,
            2,0,0,0,1,0,0,1,0,0,65,78,73,77,6,0,0,0,0,0,0,0,2,0,
            65,78,77,70,40,0,0,0,0,0,0,0,0,0,1,0,0,1,0,0,70,0,0,2,
            86,80,56,76,15,0,0,0,47,1,64,0,0,7,16,253,143,254,7,34,162,255,1,0,
            65,78,77,70,40,0,0,0,0,0,0,0,0,0,1,0,0,1,0,0,30,0,0,0,
            86,80,56,76,15,0,0,0,47,1,64,0,0,7,208,255,136,254,7,34,162,255,1,0,
            65,78,77,70,40,0,0,0,0,0,0,0,0,0,1,0,0,1,0,0,110,0,0,0,
            86,80,56,76,15,0,0,0,47,1,64,0,0,7,16,209,255,254,7,34,162,255,1,0};
        const auto source = std::as_bytes(std::span(bytes));
        const std::array<Pixel,3> colors{{{65535,0,0,65535},{0,65535,0,65535},{0,0,65535,65535}}};
        constexpr std::array<unsigned,3> times{70,30,110};
        unsigned count = 0;
        const auto info = decode_webp_animation(source,[&](auto i,const Frame& f,auto p){
            if (i != count || i >= colors.size() || p.size() != 4 ||
                f.duration.numerator != times[i] || f.duration.denominator != 1000 ||
                !std::all_of(p.begin(),p.end(),[&](Pixel value){return value == colors[i];}))
                throw std::runtime_error("WebP animation pixel or time oracle mismatch");
            ++count;
        });
        if (count != 3 || info.frames != 3 || info.width != 2 || info.height != 2 ||
            info.loop_count != 2 || info.background_argb != 0)
            throw std::runtime_error("WebP animation metadata mismatch");
        const auto ignore = [](auto,const auto&,auto){};
        const auto rejects = [&](auto input,Limits limits = {}) {
            try { decode_webp_animation(input,ignore,limits); }
            catch (const std::runtime_error&) { return; }
            throw std::runtime_error("Invalid or over-budget WebP accepted");
        };
        for (std::size_t i=0; i<source.size(); ++i) rejects(source.first(i));
        Limits limits; limits.max_frames=2; rejects(source,limits);
        limits.max_frames=3; limits.max_total_pixels=11; rejects(source,limits);
        auto corrupted=bytes; corrupted[4]=0; rejects(std::as_bytes(std::span(corrupted)));
        std::cout << "Native WebP sequence passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
