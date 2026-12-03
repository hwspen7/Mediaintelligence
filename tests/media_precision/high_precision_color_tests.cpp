#include "image_processing/high_precision_color.hpp"
#include "video_processing/video_p010.hpp"
#include "perceptual_quality/float64_quality.hpp"
#include <iostream>

namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
void near(double actual,double expected,double tolerance,const char* message){
    require(std::abs(actual-expected)<=tolerance,message);
}
template<class F> void rejects(F&& f){
    bool failed=false;
    try{f();}catch(const std::invalid_argument&){failed=true;}
    require(failed,"Invalid precision input accepted");
}
}
int main(){
    try{
        using namespace media::color;
        near(pq_eotf(.508078421517399),100.,1e-8,"PQ 100-nit reference");
        near(pq_eotf(.751827096247041),1000.,1e-7,"PQ 1000-nit reference");
        near(pq_eotf(1.),10000.,1e-8,"PQ peak");
        near(pq_inverse_eotf(100.),.508078421517399,1e-12,"PQ inverse reference");
        near(hlg_inverse_oetf(.5),1./12.,1e-14,"HLG breakpoint");
        near(hlg_oetf(1./12.),.5,1e-14,"HLG forward breakpoint");
        near(hlg_display({1.,1.,1.},1000.)[0],1000.,1e-3,"HLG reference peak");
        const auto black=decode_codes({64,512,512},10,{9,16,9,false});
        const auto white=decode_codes({940,512,512},10,{9,16,9,false});
        for(std::size_t i=0;i<3;++i){
            near(black[i],0,1e-15,"Narrow-range 10-bit black");
            near(white[i],1,1e-15,"Narrow-range 10-bit white");
        }
        const auto gray=convert_to_bt709({.25,.25,.25},9);
        for(auto c:gray)near(c,.25,1e-12,"Neutral gamut conversion");
        near(tone_map({1000.,1000.,1000.},9,1000.,100.,50.)[0],100.,1e-9,"Tone-map peak");
        near(tone_map({25.,25.,25.},9,1000.,100.,50.)[0],25.,1e-12,"Tone-map identity");
        double previous=0;
        for(unsigned i=0;i<=1000;++i){
            const auto mapped=tone_map({static_cast<double>(i),static_cast<double>(i),
                static_cast<double>(i)},9,1000.,100.,50.)[0];
            require(mapped>=previous&&mapped<=100.+1e-9,"Monotonic HDR shoulder");
            previous=mapped;
        }
        near(composite_srgb(0.,.5),.7353569830524495,1e-12,"Linear-light alpha over white");
        near(composite_srgb(0.,.5,0.),0.,1e-15,"Linear-light alpha over black");
        near(composite_srgb(.123456789,1.),.123456789,0.,"Opaque samples unchanged");
        const auto pq_review=nclx_review_rgb({.508078421517399,.508078421517399,.508078421517399},{9,16,9,true});
        require(pq_review[0]>.7&&pq_review[0]<1.&&std::abs(pq_review[0]-pq_review[1])<1e-12,"PQ review conversion");
        const auto hlg_review=nclx_review_rgb({.5,.5,.5},{9,18,9,true});
        require(hlg_review[0]>0.&&hlg_review[0]<1.,"HLG review conversion");
        const auto pq_video=media::p010_proxy({.508078421517399,.508078421517399,.508078421517399},
            media::VideoYuvMatrix::bt2020,media::VideoTransfer::pq);
        require(std::abs(static_cast<double>(pq_video[0])-pq_review[0]*255.)<1.,"Image/video HDR review policy agreement");
        const auto custom=chromaticities_to_bt709({.708f,.292f,.170f,.797f,.131f,.046f,.3127f,.3290f});
        const auto custom_red=multiply(custom,{1.,0.,0.});
        const auto ref_red=convert_to_bt709({1.,0.,0.},9);
        for(unsigned k=0;k<3;++k)near(custom_red[k],ref_red[k],2e-6,"EXR declared BT2020 oracle");
        const auto aces=chromaticities_to_bt709({.7347f,.2653f,0.f,1.f,.0001f,-.077f,.32168f,.33767f});
        for(auto v:multiply(aces,{1.,1.,1.}))near(v,1.,1e-6,"ACES white adaptation");
        const auto grid_a=media::p010_review_signal({.5000,.5000,.5000},media::VideoTransfer::sdr);
        const auto grid_b=media::p010_review_signal({.5001,.5001,.5001},media::VideoTransfer::sdr);
        require(grid_a!=grid_b&&media::video_review_rgb8(grid_a)==media::video_review_rgb8(grid_b),"Sub-RGB8 video detail");
        const auto alpha=unpremultiply({.1,.2,.3,.5});
        near(alpha[0],.2,1e-14,"Unassociated alpha");
        require(unpremultiply({.1,.2,.3,0.})==RGBA{},"Zero alpha policy");
        rejects([]{static_cast<void>(pq_eotf(1.1));});
        rejects([]{static_cast<void>(decode_codes({0,0,0},10,{9,16,14,false}));});
        rejects([]{static_cast<void>(display_linear_nits({.2,.3,.4},{2,16,9,true}));});
        using namespace media::precision;
        const double d=std::ldexp(1.,-40);
        const std::array<double,4> samples{1.,1.+d,1.+2*d,1.+3*d};
        const auto q=analyze_float64(samples,2,2,0.,2.);
        near(q.mean,1.+1.5*d,1e-15,"Float64 mean");
        near(q.variance,1.25*d*d,1e-35,"Float64 variance below Float32 resolution");
        require(q.min==1.&&q.max==1.+3*d&&q.edge_energy>0,"Float64 variation preserved");
        std::array<std::byte,16> little{},big{};
        for(std::size_t i=0;i<2;++i){
            const auto bits=std::bit_cast<std::uint64_t>(samples[i]);
            for(unsigned j=0;j<8;++j){
                const auto byte=static_cast<std::byte>((bits>>(8*j))&255u);
                little[i*8+j]=byte;big[i*8+7-j]=byte;
            }
        }
        require(decode_binary64(little,true)==decode_binary64(big,false),"Float64 endian identity");
        require(decode_binary64(little,true)[1]==samples[1],"Float64 exact bit preservation");
        rejects([&]{static_cast<void>(analyze_float64(samples,2,2,0.,1.));});
        rejects([&]{static_cast<void>(decode_binary64(std::span<const std::byte>(little).first(15),true));});
        std::cout<<"HDR and Float64 mathematical oracles passed\n";
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
