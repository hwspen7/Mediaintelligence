#include "image_processing/gif_sequence.hpp"
#include <iostream>
#include <initializer_list>
#include <utility>

namespace {
using namespace media::sequence;
void require(bool yes, const char* message) {
    if (!yes) throw std::runtime_error(message);
}
template<class Fn> void rejects(Fn&& fn) {
    bool rejected = false;
    try { fn(); } catch (const std::runtime_error&) { rejected = true; }
    require(rejected, "Malformed or excessive sequence accepted");
}
constexpr Pixel clear{}, red{65535,0,0,65535}, green{0,65535,0,65535};
constexpr Pixel blue{0,0,65535,65535};
void compositor_tests() {
    Compositor c(2,2,clear);
    std::vector<Pixel> full(4,red), one{green}, transparent{clear};
    c.push({{0,0,2,2},{1,3}},full,[&](auto index, const Frame& f, auto p) {
        require(index == 0 && f.duration.denominator == 3 && p[3] == red,"Full frame");
    });
    c.push({{1,0,1,1},{7,100},Blend::source,Disposal::previous},one,
        [&](auto index, const Frame&, auto p) {
            require(index == 1 && p[1] == green && p[2] == red,"Partial previous");
        });
    c.push({{0,1,1,1},{0,100},Blend::over,Disposal::background,blue},transparent,
        [&](auto, const Frame&, auto p) {
            require(p[1] == red && p[2] == red,"Restore previous and transparent over");
        });
    c.push({{1,1,1,1},{1,1},Blend::source},transparent,[&](auto,const Frame&,auto p) {
        require(p[2] == blue && p[3] == clear,"Restore background and source replacement");
    });
    require(over({65535,0,0,32768},blue) == Pixel{32768,0,32767,65535},"Integer alpha oracle");
    require(over({65535,0,0,32768},{0,0,65535,32768}) ==
        Pixel{43690,0,21845,49152},"Translucent alpha oracle");
    rejects([&]{ c.push({{2,0,1,1},{1,1}},one,[](auto,const auto&,auto){}); });
    rejects([&]{ c.push({{0,0,1,1},{1,0}},one,[](auto,const auto&,auto){}); });
    Limits limits; limits.max_total_pixels = 4;
    Compositor bounded(2,2,clear,limits);
    bounded.push({{0,0,1,1},{0,1}},one,[](auto,const auto&,auto){});
    rejects([&]{ bounded.push({{0,0,1,1},{0,1}},one,[](auto,const auto&,auto){}); });
    Compositor poisoned(1,1,clear);
    rejects([&]{ poisoned.push({{0,0,1,1},{0,1}},one,[](auto,const auto&,auto){
        throw std::runtime_error("Sink failure");
    }); });
    rejects([&]{ poisoned.push({{0,0,1,1},{0,1}},one,[](auto,const auto&,auto){}); });
    PageBudget pages(limits);
    require(pages.accept(1,2) == 2 && pages.accept(2,1) == 2,"Independent page dimensions");
    rejects([&]{ static_cast<void>(pages.accept(1,1)); });
}
void append(std::vector<std::byte>& data,std::initializer_list<unsigned> list) {
    for (const auto n : list) data.push_back(static_cast<std::byte>(n));
}
std::vector<std::byte> fixture() {
    std::vector<std::byte> d;
    // 2x1 logical screen, four global palette entries: black, red, green, blue.
    append(d,{71,73,70,56,57,97,2,0,1,0,0x81,0,0,
              0,0,0,255,0,0,0,255,0,0,0,255});
    append(d,{0x21,0xff,11,78,69,84,83,67,65,80,69,50,46,48,3,1,0,0,0});
    // Graphic control: transparent index 0, keep, 7 centiseconds.
    append(d,{0x21,0xf9,4,5,7,0,0,0,0x2c,0,0,0,0,2,0,1,0,0});
    // LZW min=2: clear, red, clear, red, end (3-bit codes).
    append(d,{2,2,0x0c,0x53,0});
    // Restore previous: green patch at x=1.
    append(d,{0x21,0xf9,4,13,3,0,0,0,0x2c,1,0,0,0,1,0,1,0,0,2,2,0x54,1,0});
    // Transparent patch: prior red must be restored at x=1.
    append(d,{0x21,0xf9,4,5,0,0,0,0,0x2c,1,0,0,0,1,0,1,0,0,2,2,0x44,1,0,0x3b});
    return d;
}
void gif_tests() {
    const auto data = fixture();
    std::uint32_t callbacks = 0;
    const auto info = decode_gif(data,[&](auto index,const Frame& f,auto p){
        require(index == callbacks++ && p.size() == 2,"GIF frame order");
        require(p[0] == red && p[1] == (index == 1 ? green : red),"GIF pixels");
        require(f.duration.denominator == 100 && f.duration.numerator ==
            (index == 0 ? 7u : index == 1 ? 3u : 0u),"GIF raw timing");
    });
    require(info.width == 2 && info.height == 1 && info.frames == 3 &&
        callbacks == 3 && info.has_repeat && info.repeat == 0,"GIF sequence metadata");
    const auto ignore = [](auto,const auto&,auto){};
    for (std::size_t n = 0; n < data.size(); ++n)
        rejects([&]{ decode_gif(std::span<const std::byte>(data).first(n),ignore); });
    auto trailing = data; trailing.push_back(std::byte{0});
    rejects([&]{ decode_gif(trailing,ignore); });
    Limits limits; limits.max_frames = 2;
    rejects([&]{ decode_gif(data,ignore,limits); });
    limits.max_frames = 4; limits.max_total_pixels = 5;
    rejects([&]{ decode_gif(data,ignore,limits); });
    limits.max_total_pixels = 100; limits.max_input_bytes = data.size()-1;
    rejects([&]{ decode_gif(data,ignore,limits); });
    // Dictionary growth and KwKwK with independently packed codes.
    const std::array<std::uint8_t,2> growth{0x44,0x5c};
    require(gif_detail::lzw(growth,2,4) == std::vector<std::uint8_t>({0,1,0,1}),
        "GIF dictionary growth");
    const std::array<std::uint8_t,2> special{0x84,0x0b};
    require(gif_detail::lzw(special,2,3) == std::vector<std::uint8_t>({0,0,0}),
        "GIF KwKwK");
    rejects([&]{ static_cast<void>(gif_detail::lzw(growth,2,3)); });
}
}
int main() {
    try {
        compositor_tests();
        gif_tests();
        std::cout << "Image sequence core passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
