#include "media/review_grouping.hpp"
#include "media/image_detail.hpp"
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
        std::stop_source source;source.request_stop();
        reject([&]{static_cast<void>(media::review_cliques(3,chain,source.get_token()));});
        std::cout<<"Direct review grouping passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
