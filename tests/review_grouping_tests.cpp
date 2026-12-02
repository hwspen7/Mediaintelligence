#include "media/review_grouping.hpp"
#include "media/image_detail.hpp"
#include "media/image_registration.hpp"
#include "media/video_candidates.hpp"
#include <iostream>
#include <array>
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
template<class F>void reject(F f){try{f();}catch(const std::exception&){return;}throw std::runtime_error("Invalid review accepted");}
}
int main(){
    try{
        const std::array chain{media::ReviewEdge{0,1,.99},media::ReviewEdge{1,2,.99}};
        const auto groups=media::review_cliques(3,chain);
        require(groups==std::vector<std::vector<std::size_t>>{{0,1}},"Transitive false merge");
        const std::array weighted_chain{media::ReviewEdge{0,1,.97},media::ReviewEdge{1,2,.999}};
        require(media::review_cliques(3,weighted_chain)==std::vector<std::vector<std::size_t>>{{1,2}},
            "Prefer stronger evidence over file path order");
        const std::array triangle{media::ReviewEdge{1,2,.98},media::ReviewEdge{0,2,.97},media::ReviewEdge{0,1,.99}};
        require(media::review_cliques(4,triangle)==std::vector<std::vector<std::size_t>>{{0,1,2}},"Direct clique");
        const std::array reversed{media::ReviewEdge{1,0,.99}};
        reject([&]{static_cast<void>(media::review_cliques(3,reversed));});
        const std::array repeated{media::ReviewEdge{0,1,.99},media::ReviewEdge{0,1,.98}};
        reject([&]{static_cast<void>(media::review_cliques(3,repeated));});
        const std::array outside{media::ReviewEdge{0,4,.99}};
        reject([&]{static_cast<void>(media::review_cliques(3,outside));});
        // Equal 8x8 RGB bin averages, different high-frequency structures.
        // A color-grid-only matcher cannot tell these images apart.
        std::vector<std::byte> stripes(32*32*3),checker(stripes.size()),flat(stripes.size(),std::byte{128});
        for(unsigned y=0;y<32;++y)for(unsigned x=0;x<32;++x)for(unsigned c=0;c<3;++c){
            stripes[(y*32+x)*3+c]=((x/2)%2)?std::byte{240}:std::byte{16};
            checker[(y*32+x)*3+c]=((x/2+y/2)%2)?std::byte{240}:std::byte{16};
        }
        const auto a=media::describe_image({32,32,stripes}),b=media::describe_image({32,32,checker});
        require(media::compare_images(a,b,false).similarity==1,"Equal coarse color evidence");
        const auto da=media::describe_detail({32,32,stripes}),db=media::describe_detail({32,32,checker});
        const auto self=media::compare_detail(da,da,0);
        require(self.informative&&self.luma_similarity==1&&self.gradient_cosine==1,"Fine-detail self");
        for(unsigned turn=0;turn<4;++turn){
            const auto different=media::compare_detail(da,db,turn);
            require(different.luma_similarity<.94&&different.gradient_cosine<.90,"Fine-detail hard negative");
        }
        const auto low=media::describe_detail({32,32,flat});
        require(!media::compare_detail(low,low,0).informative,"Flat image is not strong near-match evidence");
        auto damaged=da;damaged.luma[0]=-1.f;
        reject([&]{static_cast<void>(media::compare_detail(da,damaged,0));});
        // Nonperiodic texture with distributed structure, deterministic
        // brightness/contrast change and off-center crop.
        media::ImageDetail original,exposed,rotated,crop,unrelated;
        for(unsigned y=0;y<32;++y)for(unsigned x=0;x<32;++x){
            const auto value=.45+.13*std::sin(.31*x+.12*y)+.12*std::cos(.21*y-.07*x)
                +.10*std::sin(.17*x+.03*y*y)+.05*std::cos(.08*x*y);
            original.luma[y*32+x]=static_cast<float>(value);
            exposed.luma[y*32+x]=static_cast<float>(.12+.8*value);
            unrelated.luma[y*32+x]=static_cast<float>(.45+.2*std::cos(.47*x-.32*y));
        }
        for(unsigned y=0;y<32;++y)for(unsigned x=0;x<32;++x)
            rotated.luma[y*32+x]=original.luma[x*32+31-y];
        const auto ph=media::perceptual_image(original);
        const auto eh=media::perceptual_image(exposed);
        const auto rh=media::perceptual_image(rotated);
        require(ph.informative&&eh.informative&&rh.informative,"Informative hash");
        const auto photometric=media::compare_perceptual(ph,eh);
        require(photometric.p_distance<=2&&photometric.d_distance<=2,"Exposure hash stability");
        const auto rotation=media::compare_perceptual(ph,rh);
        require(rotation.p_distance==0&&rotation.d_distance==0,"Quarter-turn hash stability");
        require(media::hash_vector(ph,0).size()==127,"Hash search feature");
        require(!media::perceptual_image(low).informative,"No flat-image hash evidence");
        const auto full=media::register_image(original,exposed,320,320,320,320,false);
        require(full.verified&&full.area==1&&full.gradient_cosine>.99,"Affine photometric verification");
        const auto rotated_match=media::register_image(original,rotated,320,320,320,320,false);
        require(rotated_match.verified&&rotated_match.area==1,"Rotated registration");
        // Resample a 24x24 region at x=6, y=2 using an independent bilinear
        // expression on the source lattice.
        for(unsigned y=0;y<32;++y)for(unsigned x=0;x<32;++x){
            const double sx=6+(x+.5)*.75-.5,sy=2+(y+.5)*.75-.5;
            const auto ix=static_cast<unsigned>(sx),iy=static_cast<unsigned>(sy);
            const auto dx=sx-ix,dy=sy-iy;
            const auto at=[&](unsigned i,unsigned j){return original.luma[j*32+i];};
            crop.luma[y*32+x]=static_cast<float>((1-dy)*((1-dx)*at(ix,iy)+dx*at(ix+1,iy))+
                dy*((1-dx)*at(ix,iy+1)+dx*at(ix+1,iy+1)));
        }
        const auto localized=media::register_image(original,crop,320,320,240,240);
        require(localized.verified&&localized.area<1&&localized.left_is_container&&
            localized.x==6&&localized.y==2&&localized.width==24&&localized.height==24,"Off-center crop registration");
        require(!media::register_image(original,unrelated,320,320,320,320).verified,"Unrelated structure");
        require(!media::register_image(low,low,320,320,320,320).verified,"Flat registration rejection");
        reject([&]{static_cast<void>(media::perceptual_image(damaged));});
        media::VideoObservation timeline;timeline.period_ms=1000;
        for(unsigned i=0;i<100;++i){
            auto g=a.regions[0];
            if(i>=39)for(unsigned j=0;j<media::visual_dimensions;++j)
                g.values[j]=(j%6<3)?.1f:.9f;
            timeline.samples.push_back({{i*1000ull,g},i*1000u});
        }
        const auto anchors=media::select_video_anchors(timeline,16);
        require(anchors.size()<=16&&anchors.front()==0&&anchors.back()==99,"Anchor coverage");
        require(std::find(anchors.begin(),anchors.end(),39)!=anchors.end(),"Scene-change anchor");
        const auto center=media::center_video_query(timeline.samples.back().frame.grid);
        require(center.values[0]==center.values[3]&&center.values[0]==center.values[24],"Pooled center query");
        media::VideoReview sparse{1000,{{0,9,0,9,5,.99,1,media::VideoSpatialMode::full}},1,1};
        require(!media::full_video_support(sparse,10,10),"Sparse interval cannot establish whole video");
        sparse.segments[0].matched=10;
        require(media::full_video_support(sparse,10,10),"Dense interval evidence");
        std::stop_source source;source.request_stop();
        reject([&]{static_cast<void>(media::review_cliques(3,chain,source.get_token()));});
        std::cout<<"Direct review grouping passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
