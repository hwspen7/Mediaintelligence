#include "media/review_grouping.hpp"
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
        std::stop_source source;source.request_stop();
        reject([&]{static_cast<void>(media::review_cliques(3,chain,source.get_token()));});
        std::cout<<"Direct review grouping passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
