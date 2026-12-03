#include "similarity_search/review_grouping.hpp"
#include "image_processing/image_detail.hpp"
#include "image_processing/image_registration.hpp"
#include "video_processing/video_candidates.hpp"
#include "image_processing/local_geometry.hpp"
#include "video_processing/video_detail_review.hpp"
#include "video_processing/long_video_review.hpp"
#include "perceptual_quality/representative_quality.hpp"
#include "image_processing/projective_geometry.hpp"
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
        // Known geometric transform with independently constructed unique
        // descriptors and three descriptor-correct but spatially wrong points.
        media::LocalFeatures local_a{192,192,{}},local_b{192,192,{}};
        std::uint32_t random=17;
        for(unsigned i=0;i<16;++i){
            media::LocalPoint p;
            p.x=.16f+.18f*static_cast<float>(i%4);
            p.y=.16f+.18f*static_cast<float>(i/4);p.scale=.01f;
            for(auto& v:p.descriptor){
                random=random*1664525u+1013904223u;
                v=(random&0x80000000u)?std::int8_t{12}:std::int8_t{-12};
            }
            local_a.points.push_back(p);
            auto q=p;
            q.x=.8f*(.8660254f*p.x-.5f*p.y)+.3f;
            q.y=.8f*(.5f*p.x+.8660254f*p.y)+.1f;
            if(i>=13){q.x=.02f+.02f*static_cast<float>(i-13);q.y=.95f;}
            local_b.points.push_back(q);
        }
        const auto consensus=media::verify_local(local_a,local_b);
        require(consensus.verified&&consensus.matches==16&&consensus.inliers==13&&
            std::abs(consensus.scale-.8)<.001&&std::abs(consensus.rotation_degrees-30)<.01,
            "Similarity consensus with geometric outliers");
        auto affine=local_a;
        for(auto& p:affine.points){
            const auto x=p.x,y=p.y;
            p.x=.85f*x+.25f*y+.03f;p.y=.15f*x+.60f*y+.05f;
        }
        const auto affine_match=media::verify_local(local_a,affine);
        require(affine_match.verified&&affine_match.affine&&affine_match.inliers==16&&
            std::abs(affine_match.transform[0]-.85)<.001&&std::abs(affine_match.transform[1]-.25)<.001,
            "Affine consensus");
        auto perspective=local_a;
        for(auto& p:perspective.points){
            const auto x=p.x,y=p.y,z=1.f+.55f*x-.22f*y;
            p.x=(.9f*x+.06f*y+.03f)/z;p.y=(.05f*x+.8f*y+.06f)/z;
        }
        const auto homography=media::verify_projective(local_a,perspective);
        require(homography.verified&&homography.inliers==16&&std::abs(homography.homography[6]-.55)<.001,
            "Projective correspondence consensus");
        auto reflection=local_a;
        for(auto& p:reflection.points)p.x=1-p.x;
        require(!media::verify_local(local_a,reflection).verified,"Reject reflected geometry");
        require(!media::verify_projective(local_a,reflection).verified,"Reject reflected projective geometry");
        require(media::describe_local({32,32,flat}).points.empty(),"Reject flat local features");
        auto malformed=local_a;malformed.points.front().x=2;
        reject([&]{static_cast<void>(media::verify_local(malformed,local_b));});
        auto fine_a=timeline;fine_a.samples.resize(10);
        auto fine_b=fine_a;
        for(auto& sample:fine_a.samples){sample.detail=da;sample.has_detail=true;}
        for(auto& sample:fine_b.samples){sample.detail=db;sample.has_detail=true;}
        const auto fine_segment=sparse.segments[0];
        require(media::verify_video_detail(fine_a,fine_a,fine_segment).verified,"Native detail timeline parity");
        require(!media::verify_video_detail(fine_a,fine_b,fine_segment).verified,
            "Equal coarse video colors but different fine structures");
        fine_b=fine_a;fine_b.samples.front().has_detail=false;
        require(!media::verify_video_detail(fine_a,fine_b,fine_segment).verified,"Missing detail fails closed");
        media::VideoObservation long_a;long_a.period_ms=1000;
        std::uint32_t rng=197;
        for(unsigned i=0;i<800;++i){
            auto grid=a.regions[0];
            for(auto& value:grid.values){rng=rng*1664525u+1013904223u;value=static_cast<float>(rng%1000)/1000.f;}
            media::VideoSample sample{{i*1000ull,grid},i*1000u};
            sample.detail=da;sample.has_detail=true;long_a.samples.push_back(sample);
        }
        auto long_b=long_a;
        long_b.samples.erase(long_b.samples.begin(),long_b.samples.begin()+100);
        for(std::size_t i=0;i<long_b.samples.size();++i){
            long_b.samples[i].frame.milliseconds=i*1000ull;
            long_b.samples[i].actual_milliseconds=static_cast<std::uint32_t>(i*1000);
        }
        const auto long_match=media::review_long_video(long_a,long_b);
        // Bidirectional anchor retrieval compares each textured left anchor
        // to all right frames, then each textured right anchor to the left
        // frames not already queried. Verify the exact work accounting.
        std::size_t textured_left_anchors{},textured_right_anchors{};
        for(auto index:media::select_video_anchors(long_a,media::long_anchor_limit))
            if(media::review_detail::textured(long_a.samples[index].frame.grid))++textured_left_anchors;
        for(auto index:media::select_video_anchors(long_b,media::long_anchor_limit))
            if(media::review_detail::textured(long_b.samples[index].frame.grid))++textured_right_anchors;
        const auto expected_anchor_checks=textured_left_anchors*long_b.samples.size()+
            textured_right_anchors*(long_a.samples.size()-textured_left_anchors);
        require(long_match.review.segments.size()==1&&long_match.review.segments.front().left_first==100&&
            long_match.review.segments.front().matched==700&&long_match.fine.verified&&
            long_match.anchor_checks==expected_anchor_checks&&textured_left_anchors>0&&textured_right_anchors>0&&
            long_match.frame_checks<=media::long_hypothesis_limit*700,"Long shifted timeline");
        media::VideoObservation faster;faster.period_ms=1000;
        for(std::size_t i=0;i<long_a.samples.size();i+=2)faster.samples.push_back(long_a.samples[i]);
        const auto reset_time=[](media::VideoObservation& v){
            for(std::size_t i=0;i<v.samples.size();++i){
                v.samples[i].frame.milliseconds=i*1000ull;
                v.samples[i].actual_milliseconds=static_cast<std::uint32_t>(i*1000);
            }
        };
        reset_time(faster);
        const auto speed=media::review_long_video(long_a,faster);
        require(speed.review.segments.size()==1&&speed.review.segments.front().matched==400&&
            speed.review.segments.front().speed_ratio==2.,"Long 2x timeline");
        media::VideoObservation edited;edited.period_ms=1000;
        edited.samples.insert(edited.samples.end(),long_a.samples.begin()+500,long_a.samples.end());
        edited.samples.insert(edited.samples.end(),long_a.samples.begin(),long_a.samples.begin()+300);
        reset_time(edited);
        const auto pieces=media::review_long_video(long_a,edited);
        require(pieces.review.segments.size()==2&&pieces.fine.matched==600&&
            pieces.review.left_coverage==.75&&pieces.review.right_coverage==1.,"Long reordered segments");
        for(auto& sample:long_b.samples)sample.detail=db;
        require(media::review_long_video(long_a,long_b).review.segments.empty(),"Long timeline fine negative");
        const std::array quality{media::image_quality(da,32,32,1000),media::image_quality(da,64,64,900)};
        const std::array<std::size_t,2> members{0,1};
        require(media::choose_representative(members,quality)==1,"Resolution representative");
        std::stop_source source;source.request_stop();
        reject([&]{static_cast<void>(media::review_cliques(3,chain,source.get_token()));});
        std::cout<<"Direct review grouping passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
