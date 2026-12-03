#include "image_processing/image_sequence_analysis.hpp"
#include <iostream>

using namespace media::sequence;
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
FrameEvidence make(Pixel p,Duration d){
    const std::array<Pixel,4> rgba{p,p,p,p};
    std::vector<std::byte> wire(page_header+rgba.size()*8);
    const Frame f{{0,0,2,2},d,Blend::source,Disposal::keep,{}};
    static_cast<void>(write_page(wire,0,d.denominator?Kind::animation:Kind::pages,2,2,f,rgba));
    return analyze_frame(read_page(wire));
}
SequenceObservation animation(std::initializer_list<FrameEvidence> f){
    SequenceObservation s;
    s.frames=f;
    s.summary={Kind::animation,Codec::apng,static_cast<std::uint32_t>(s.frames.size()),2,2,
        Repeat::total_plays,0,0,1};
    return s;
}
}
int main(){
    try{
        {
            const std::array<Pixel,4> rgba{{{0,0,0,32768},{0,0,0,32768},{0,0,0,32768},{0,0,0,32768}}};
            std::vector<std::byte> wire(page_header+rgba.size()*8);
            const Frame f{{0,0,2,2},{1,10},Blend::source,Disposal::keep,{}};
            static_cast<void>(write_page(wire,0,Kind::animation,2,2,f,rgba,{},FrameColor::icc_srgb));
            const auto evidence=analyze_frame(read_page(wire));
            require(evidence.color==FrameColor::icc_srgb&&std::abs(evidence.white_background.mean_luma-.73535)<.0001,
                "Managed alpha and provenance");
            media::wire_write(wire,64,999);
            bool rejected=false;
            try{static_cast<void>(read_page(wire));}catch(const std::runtime_error&){rejected=true;}
            require(rejected,"Unknown sequence color rejected");
        }
        const auto red=make({65535,0,0,65535},{1,10});
        const auto half_red=make({65535,0,0,65535},{1,20});
        const auto blue=make({0,0,65535,65535},{1,10});
        const auto invisible_red=make({65535,0,0,0},{1,10});
        const auto invisible_blue=make({0,0,65535,0},{1,10});
        require(red.mean_alpha==1&&red.transparent_fraction==0,"Opaque alpha metrics");
        require(invisible_red.mean_alpha==0&&invisible_red.transparent_fraction==1&&
            invisible_red.black_background.mean_luma==0&&invisible_red.white_background.mean_luma==1,
            "Transparent background quality");
        require(frame_similarity(invisible_red,invisible_blue)==1&&
            invisible_red.rgba_sha256!=invisible_blue.rgba_sha256,"Transparent RGB evidence");
        require(std::abs(red.black_background.mean_luma-77./256)<1e-12,"Full precision luma");
        const auto a=animation({red,blue}), b=animation({half_red,half_red,blue});
        const auto split=compare_sequences(a,b);
        require(split.comparable&&split.visual_similarity>1-1e-12&&split.duration_similarity>1-1e-12&&
            !split.exact_decoded_frames,"Split display interval");
        const auto reversed=compare_sequences(a,animation({blue,red}));
        require(reversed.visual_similarity<.5&&!reversed.exact_decoded_frames,"Reordered frames");
        const auto shorter=compare_sequences(a,animation({red}));
        require(std::abs(shorter.coverage-.5)<1e-12&&std::abs(shorter.visual_similarity-.5)<1e-12,
            "Unmatched interval penalty");
        require(sequence_review_digest(a)==sequence_review_digest(a),"Stable timeline digest");
        auto equivalent=a;equivalent.frames[0].duration={2,20};
        require(sequence_review_digest(a)==sequence_review_digest(equivalent),"Rational timing canonicalization");
        auto different_repeat=a;different_repeat.summary.repeat_count=2;
        require(sequence_review_digest(a)!=sequence_review_digest(different_repeat)&&!compare_sequences(a,different_repeat).full_review_match(),"Repeat model isolation");
        require(sequence_review_digest(a)!=sequence_review_digest(animation({blue,red})),"Frame order digest");
        auto managed=a;managed.frames[0].color=FrameColor::icc_srgb;
        require(sequence_review_digest(a)!=sequence_review_digest(managed)&&!compare_sequences(a,managed).full_review_match(),"Native and managed domain isolation");
        require(std::abs(red.white_grid.values[0]-1.f)<1e-7&&red.white_grid.values[1]==0.f,"White grid evidence");
        const auto exact=compare_sequences(a,a);
        require(exact.exact_decoded_frames&&exact.visual_similarity==1&&exact.same_repeat_model,"Exact timeline");
        auto pages=a;pages.summary={Kind::pages,Codec::tiff,2,0,0,Repeat::unspecified,0,0,0};
        for(auto& p:pages.frames)p.duration={0,0};
        auto subset=pages;subset.frames.pop_back();subset.summary.frames=1;
        require(!compare_sequences(a,pages).comparable,"Page versus animation");
        const auto missing=compare_sequences(pages,subset);
        require(missing.coverage==.5&&missing.visual_similarity==.5&&!missing.exact_decoded_frames,
            "Independent page coverage");
        auto zero=a;for(auto& p:zero.frames)p.duration={0,100};
        require(compare_sequences(zero,zero).visual_similarity==1,"Zero duration evidence");
        std::stop_source cancellation;cancellation.request_stop();
        bool cancelled=false;
        try{static_cast<void>(compare_sequences(a,b,cancellation.get_token()));}
        catch(const media::Cancelled&){cancelled=true;}
        require(cancelled,"Cancellation ignored");
        std::cout<<"Image sequence analysis passed\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
