#include "professional_media/typed_rgb_projection.hpp"
#include "image_processing/image_route.hpp"
#include <iostream>
namespace {
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
void test(){
    for(const auto& e:media::image_format_registry)
        require(media::image_route(e.extension,true).still!=media::ImageRoute::unavailable,"Missing professional route");
    require(media::image_route(u8".apng",false).sequence_capable,"APNG route");
    require(media::image_route(u8".exr",false).still==media::ImageRoute::unavailable,"Missing SDK must fail closed");
    using namespace media::native_tiff;
    Page p{0,2,1,1,16,1,1,6,false,{},0};
    const std::array<std::byte,4> data{std::byte{0},std::byte{0},std::byte{255},std::byte{255}};
    std::array<std::byte,6> out{};
    media::project_typed_block({p,{0,0,2,1},data},out);
    require(out[0]==std::byte{}&&out[2]==std::byte{}&&out[3]==std::byte{255}&&out[5]==std::byte{255},"16-bit rotated gray");
    p={0,1,1,4,8,1,2,1,true,{},1};p.extra[0]=2;
    const std::array<std::byte,4> rgba{std::byte{255},std::byte{},std::byte{},std::byte{128}};
    std::array<std::byte,3> color{};
    media::project_typed_block({p,{0,0,1,1},rgba},color);
    require(color[0]==std::byte{255}&&color[1]==std::byte{127}&&color[2]==std::byte{127},"Straight alpha white projection");
    p={0,1,1,3,64,3,2,1,true,{},0};
    const std::array<double,3> f{2.,1.,0.};
    media::project_typed_block({p,{0,0,1,1},std::as_bytes(std::span(f))},color);
    require(color[0]>color[1]&&color[1]>color[2],"Fixed floating exposure");
    const std::array<double,3> bad{std::numeric_limits<double>::quiet_NaN(),0.,0.};
    bool rejected=false;
    try{media::project_typed_block({p,{0,0,1,1},std::as_bytes(std::span(bad))},color);}
    catch(const std::runtime_error&){rejected=true;}
    require(rejected,"Nonfinite input not silently projected");
}
}
int main(){try{test();std::cout<<"Unified typed projection and routes passed\n";return 0;}
catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
