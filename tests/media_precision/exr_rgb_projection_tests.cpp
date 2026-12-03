#include "professional_media/exr_rgb_projection.hpp"
#include <iostream>
int main(){
    try{
        media::ExrRgbProjection p;
        const std::array<float,4> red{1.f,1.f,1.f,1.f},zero{};
        const auto add=[&](unsigned i,int x,int y,unsigned w,unsigned h){
            const media::native_exr::Chunk c{0,i,4,1,0,0,x,y,w,h,3};
            const auto n=w*h;
            p.accept({c,0,2,1,1,w,h,n,"R",std::as_bytes(std::span(red).first(n))});
            p.accept({c,1,2,1,1,w,h,n,"G",std::as_bytes(std::span(zero).first(n))});
            p.accept({c,2,2,1,1,w,h,n,"B",std::as_bytes(std::span(zero).first(n))});
        };
        add(0,0,0,2,2);add(1,1,0,1,2);add(2,0,1,2,1);add(3,1,1,1,1);
        const auto out=p.finish({1,4,12});
        if(out.dimensions.width!=3||out.dimensions.height!=3||out.rgb.size()!=27)
            throw std::runtime_error("EXR edge tile geometry");
        for(std::size_t i=0;i<out.rgb.size();i+=3)
            if(out.rgb[i]!=std::byte{188}||out.rgb[i+1]!=std::byte{}||out.rgb[i+2]!=std::byte{})
                throw std::runtime_error("EXR linear display projection");
        media::ExrRgbProjection custom(true);
        const media::native_exr::Chunk c{0,0,1,0,0,0,0,0,1,1,3,true,
            {.708f,.292f,.170f,.797f,.131f,.046f,.3127f,.3290f}};
        const std::array<float,1> v{.2f},z{};
        custom.accept({c,0,2,1,1,1,1,1,"R",std::as_bytes(std::span(v))});
        custom.accept({c,1,2,1,1,1,1,1,"G",std::as_bytes(std::span(z))});
        custom.accept({c,2,2,1,1,1,1,1,"B",std::as_bytes(std::span(z))});
        std::vector<double> precise;
        static_cast<void>(custom.finish({1,1,3},&precise));
        if(precise.size()!=3||std::abs(precise[0]-media::color::srgb_signal(.1660491))>2e-6)
            throw std::runtime_error("EXR custom primaries numeric oracle");
        std::cout<<"EXR base-level tile RGB projection passed\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
