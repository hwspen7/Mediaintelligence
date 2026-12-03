#pragma once
#include "video_processing/hevc_sps_color.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>
namespace media {
struct HevcMp4Color {
    unsigned depth{},primaries{},transfer{},matrix{};
    std::optional<bool> full_range;
};
// A bounded random-access ISO BMFF walker. Reads only structural headers
// and small metadata payloads, never mdat. HEVC selection is unambiguous
// only for a single video track and a single sample description.
template<class Read>
std::optional<HevcMp4Color> read_hevc_mp4_color(std::uint64_t length,Read read){
    struct Box{std::uint64_t begin{},end{};std::array<char,4> type{};};
    std::size_t visited{};
    const auto be=[](std::span<const std::byte> data){
        std::uint64_t v{};
        for(auto b:data)v=(v<<8)|std::to_integer<unsigned>(b);
        return v;
    };
    const auto fetch=[&](std::uint64_t offset,std::span<std::byte> data){
        if(offset>length||data.size()>length-offset)throw std::invalid_argument("MP4 metadata read extent");
        read(offset,data);
    };
    const auto boxes=[&](std::uint64_t start,std::uint64_t end,auto visit){
        while(start<end){
            if(++visited>16384||end-start<8)throw std::invalid_argument("MP4 box budget or extent");
            std::array<std::byte,16> header{};
            fetch(start,std::span(header).first(8));
            auto size=be(std::span(header).first(4));
            std::uint64_t head=8;
            if(size==1){
                if(end-start<16)throw std::invalid_argument("Truncated MP4 large box");
                fetch(start+8,std::span(header).subspan(8,8));
                size=be(std::span(header).subspan(8,8));head=16;
            }else if(size==0)size=end-start;
            if(size<head||size>end-start)throw std::invalid_argument("Invalid MP4 box size");
            Box b{start+head,start+size,{}};
            for(unsigned k=0;k<4;++k)b.type[k]=static_cast<char>(std::to_integer<unsigned>(header[4+k]));
            visit(b);start+=size;
        }
    };
    const auto is=[](const Box& b,std::string_view t){return std::string_view(b.type.data(),4)==t;};
    const auto child=[&](const Box& parent,std::string_view type){
        std::optional<Box> result;
        boxes(parent.begin,parent.end,[&](const Box& b){
            if(is(b,type)){
                if(result)throw std::invalid_argument("Duplicate MP4 metadata box");
                result=b;
            }
        });
        return result;
    };
    const auto moov=child(Box{0,length,{}},"moov");
    if(!moov)return {};
    std::optional<Box> video;
    boxes(moov->begin,moov->end,[&](const Box& track){
        if(!is(track,"trak"))return;
        const auto mdia=child(track,"mdia");
        if(!mdia)return;
        const auto handler=child(*mdia,"hdlr");
        if(!handler||handler->end-handler->begin<12)throw std::invalid_argument("Invalid MP4 handler");
        std::array<std::byte,12> data{};fetch(handler->begin,data);
        if(be(std::span(data).subspan(8,4))!=0x76696465u)return; // vide
        if(video)throw std::invalid_argument("Ambiguous MP4 video tracks for HEVC color");
        video=mdia;
    });
    if(!video)return {};
    const auto minf=child(*video,"minf");
    const auto stbl=minf?child(*minf,"stbl"):std::optional<Box>{};
    const auto stsd=stbl?child(*stbl,"stsd"):std::optional<Box>{};
    if(!stsd||stsd->end-stsd->begin<8)throw std::invalid_argument("Missing MP4 sample description");
    std::array<std::byte,8> entries{};fetch(stsd->begin,entries);
    if(be(std::span(entries).subspan(4,4))!=1)throw std::invalid_argument("Ambiguous MP4 sample descriptions");
    std::optional<HevcMp4Color> result;
    unsigned count{};
    boxes(stsd->begin+8,stsd->end,[&](const Box& entry){
        if(++count!=1)throw std::invalid_argument("Unexpected MP4 sample entry count");
        if(!is(entry,"hvc1")&&!is(entry,"hev1"))return;
        if(entry.end-entry.begin<78)throw std::invalid_argument("Truncated HEVC visual sample entry");
        const Box children{entry.begin+78,entry.end,{}};
        const auto config=child(children,"hvcC");
        if(!config||config->end-config->begin<23)throw std::invalid_argument("Missing HEVC configuration");
        std::array<std::byte,23> hvcc{};fetch(config->begin,hvcc);
        if(hvcc[0]!=std::byte{1})throw std::invalid_argument("Unknown HEVC configuration version");
        const auto luma=8u+(std::to_integer<unsigned>(hvcc[17])&7u);
        const auto chroma=8u+(std::to_integer<unsigned>(hvcc[18])&7u);
        if(luma!=chroma||(luma!=8&&luma!=10))throw std::invalid_argument("Unsupported HEVC depth");
        HevcMp4Color color;color.depth=luma;
        const auto colr=child(children,"colr");
        if(colr){
            if(colr->end-colr->begin<4)throw std::invalid_argument("Truncated MP4 color type");
            std::array<std::byte,11> data{};
            fetch(colr->begin,std::span(data).first(4));
            const auto type=be(std::span(data).first(4));
            if(type==0x6e636c78u||type==0x6e636c63u){ // nclx / nclc
                const std::size_t bytes=type==0x6e636c78u?11:10;
                if(colr->end-colr->begin!=bytes)throw std::invalid_argument("Invalid MP4 color extent");
                fetch(colr->begin,std::span(data).first(bytes));
                color.primaries=static_cast<unsigned>(be(std::span(data).subspan(4,2)));
                color.transfer=static_cast<unsigned>(be(std::span(data).subspan(6,2)));
                color.matrix=static_cast<unsigned>(be(std::span(data).subspan(8,2)));
                if(bytes==11){
                    const auto range=std::to_integer<unsigned>(data[10]);
                    if(range&127u)throw std::invalid_argument("Invalid nclx reserved bits");
                    color.full_range=(range&128u)!=0;
                }
            }
        }
        // hvcC arrays carry the actual SPS. Container tags may use CICP
        // unspecified (2), or be absent entirely. Explicit contradictions
        // are rejected instead of guessing a color pipeline.
        const auto extent=config->end-config->begin;
        if(extent>1024u*1024u)throw std::invalid_argument("HEVC configuration budget");
        std::vector<std::byte> record(static_cast<std::size_t>(extent));
        fetch(config->begin,record);
        std::size_t pos=23;
        const auto merge=[](unsigned& dest,unsigned value){
            if(!value||value==2)return;
            if(dest&&dest!=2&&dest!=value)throw std::invalid_argument("Conflicting HEVC color metadata");
            dest=value;
        };
        const auto read16=[&]{
            if(record.size()-pos<2)throw std::invalid_argument("Truncated HEVC NAL array");
            const auto v=static_cast<unsigned>(be(std::span(record).subspan(pos,2)));pos+=2;return v;
        };
        const auto arrays=std::to_integer<unsigned>(record[22]);
        unsigned nals{};
        for(unsigned a=0;a<arrays;++a){
            if(pos==record.size())throw std::invalid_argument("Truncated HEVC array header");
            const auto nal_type=std::to_integer<unsigned>(record[pos++])&63u;
            const auto total=read16();
            for(unsigned k=0;k<total;++k){
                const auto bytes=read16();
                if(++nals>4096||!bytes||bytes>record.size()-pos)throw std::invalid_argument("Invalid HEVC NAL extent");
                if(nal_type==33){
                    const auto sps=parse_hevc_sps_color(std::span(record).subspan(pos,bytes));
                    if(sps.depth!=color.depth)throw std::invalid_argument("Conflicting HEVC bit depth");
                    merge(color.primaries,sps.primaries);merge(color.transfer,sps.transfer);merge(color.matrix,sps.matrix);
                    if(sps.full_range.has_value()){
                        if(color.full_range.has_value()&&color.full_range!=sps.full_range)
                            throw std::invalid_argument("Conflicting HEVC range");
                        color.full_range=sps.full_range;
                    }
                }
                pos+=bytes;
            }
        }
        if(pos!=record.size())throw std::invalid_argument("Trailing HEVC configuration data");
        result=color;
    });
    if(count!=1)throw std::invalid_argument("Missing MP4 sample entry");
    return result;
}
}
