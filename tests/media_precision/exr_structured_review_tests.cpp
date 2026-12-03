#include "professional_media/exr_structured_review.hpp"
#include <iostream>

namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
struct Result {
    media::ExrStructuredReview native;
    std::map<unsigned,std::vector<std::byte>> pixels;
};
Result fixture(bool change=false,bool volume=false){
    using namespace media::native_exr;
    media::ExrStructuredBuilder builder(true);
    Result out;
    const media::ExrPartVisitor visitor=[&](unsigned part,media::RgbView v){
        require(v.width==2&&v.height==1,"EXR projection geometry");
        require(out.pixels.emplace(part,std::vector<std::byte>(v.pixels.begin(),v.pixels.end())).second,"Duplicate EXR projection");
    };
    const auto emit=[&](Chunk c,unsigned index,std::string_view name,std::span<const float> samples){
        builder.accept({c,index,2,1,1,c.width,c.height,static_cast<unsigned>(samples.size()),name,std::as_bytes(samples)},visitor);
    };
    const Chunk flat{0,0,1,0,0,0,-4,-3,2,1,3};
    const std::array<float,2> r{1.f,change?.5f:1.f},g{.5f,.5f},b{};
    emit(flat,0,"B",b);emit(flat,1,"G",g);emit(flat,2,"R",r);
    const Chunk deep{1,0,1,2,0,0,0,0,2,1,volume?6u:5u};
    const std::array<std::uint32_t,2> counts{2,0};
    builder.accept({deep,count_channel,counts_type,1,1,2,1,2,{},std::as_bytes(std::span(counts))},visitor);
    const std::array<float,2> alpha{.5f,.5f},red{0.f,.5f},green{.5f,0.f},z{2.f,1.f};
    emit(deep,0,"A",alpha);emit(deep,1,"B",b);emit(deep,2,"G",green);emit(deep,3,"R",red);emit(deep,4,"Z",z);
    if(volume)emit(deep,5,"ZBack",z);
    const Chunk scientific{2,0,1,0,0,0,0,0,2,1,1};
    const std::array<float,2> depth{std::numeric_limits<float>::quiet_NaN(),-2.f};
    emit(scientific,0,"Z",depth);
    out.native=builder.finish({3,3,volume?11u:10u},visitor);
    return out;
}
void tests(){
    const auto a=fixture(),b=fixture(),c=fixture(true),v=fixture(false,true);
    require(a.native.native_layout_sha256==b.native.native_layout_sha256&&
        a.native.native_layout_sha256!=c.native.native_layout_sha256,"EXR native digest sensitivity");
    require(a.native.parts.size()==3&&a.native.parts[0].projected&&a.native.parts[1].projected&&
        !a.native.parts[2].projected&&a.pixels.size()==2,"EXR part projection coverage");
    const std::vector<std::byte> expected_flat{std::byte{188},std::byte{137},std::byte{0},
        std::byte{188},std::byte{137},std::byte{0}};
    const std::vector<std::byte> expected_deep{std::byte{188},std::byte{165},std::byte{137},
        std::byte{255},std::byte{255},std::byte{255}};
    require(a.pixels.at(0)==expected_flat&&a.pixels.at(1)==expected_deep,"EXR point alpha compositing oracle");
    const auto& counts=a.native.channels.at({1,0,0,media::native_exr::count_channel});
    require(counts.samples==2&&counts.minimum==0&&counts.maximum==2&&counts.mean==1&&counts.variance()==1,
        "Deep sample count statistics");
    const auto& depth=a.native.channels.at({2,0,0,0});
    require(depth.samples==2&&depth.nan==1&&depth.finite==1&&depth.minimum==-2&&depth.maximum==-2,
        "Nonfinite native science channel statistics");
    require(!v.native.parts[1].projected&&v.native.channels.contains({1,0,0,5}),"Volume remains native-only");
}
}
int main(){
    try{tests();std::cout<<"Structured EXR flat/deep, native counts, nonfinite and volume policy passed\n";return 0;}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
