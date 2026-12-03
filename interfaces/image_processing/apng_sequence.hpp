#pragma once
#include "image_processing/image_sequence.hpp"
#include <array>
#include <optional>
#include <string_view>

namespace media::sequence {

struct ApngInfo {
    std::uint32_t width{}, height{}, frames{}, plays{};
    bool default_is_frame{};
};
namespace apng_detail {
inline constexpr std::array<std::byte,8> signature{
    std::byte{137},std::byte{80},std::byte{78},std::byte{71},
    std::byte{13},std::byte{10},std::byte{26},std::byte{10}};
inline std::uint32_t be(std::span<const std::byte> b,std::size_t at,unsigned n=4) {
    if(n>4 || at>b.size() || n>b.size()-at) throw std::runtime_error("Truncated PNG integer");
    std::uint32_t value=0;
    for(unsigned i=0;i<n;++i) value=(value<<8)|std::to_integer<unsigned>(b[at+i]);
    return value;
}
inline void put(std::span<std::byte> b,std::size_t at,std::uint32_t value) {
    if(at>b.size() || b.size()-at<4) throw std::runtime_error("PNG integer extent");
    for(unsigned i=0;i<4;++i) b[at+i]=static_cast<std::byte>((value>>(24-8*i))&255u);
}
inline constexpr auto crc_table=[] {
    std::array<std::uint32_t,256> result{};
    for(std::uint32_t i=0;i<256;++i) {
        auto value=i;
        for(unsigned j=0;j<8;++j) value=(value>>1)^((value&1u)?0xedb88320u:0u);
        result[i]=value;
    }
    return result;
}();
inline std::uint32_t crc(std::span<const std::byte> b) {
    std::uint32_t value=0xffffffffu;
    for(auto x:b) value=crc_table[(value^std::to_integer<unsigned>(x))&255u]^(value>>8);
    return value^0xffffffffu;
}
inline void append(std::vector<std::byte>& target,std::span<const std::byte> data,
                   std::uint64_t cap) {
    if(target.size()>cap || data.size()>cap-target.size())
        throw std::runtime_error("APNG reconstruction budget exceeded");
    target.insert(target.end(),data.begin(),data.end());
}
inline void chunk(std::vector<std::byte>& target,std::string_view kind,
                  std::span<const std::byte> data,std::uint64_t cap) {
    if(kind.size()!=4 || data.size()>0x7fffffffu || target.size()>cap ||
        12ull+data.size()>cap-target.size())
        throw std::runtime_error("APNG chunk extent exceeds policy");
    const auto at=target.size();
    target.resize(at+12+data.size());
    auto bytes=std::span<std::byte>(target);
    put(bytes,at,static_cast<std::uint32_t>(data.size()));
    for(unsigned i=0;i<4;++i) bytes[at+4+i]=static_cast<std::byte>(kind[i]);
    std::copy(data.begin(),data.end(),bytes.begin()+static_cast<std::ptrdiff_t>(at+8));
    put(bytes,at+8+data.size(),crc(bytes.subspan(at+4,4+data.size())));
}
inline bool type_valid(std::string_view s) {
    return s.size()==4 && std::all_of(s.begin(),s.end(),[](char c) {
        return (c>='A'&&c<='Z')||(c>='a'&&c<='z');
    }) && s[2]>='A'&&s[2]<='Z';
}
inline bool valid_depth(unsigned depth,unsigned color) {
    switch(color) {
        case 0:return depth==1||depth==2||depth==4||depth==8||depth==16;
        case 2:case 4:case 6:return depth==8||depth==16;
        case 3:return depth==1||depth==2||depth==4||depth==8;
        default:return false;
    }
}
} // namespace apng_detail

// Strict APNG chunk demultiplexing. For each frame, reconstruct a standalone
// PNG containing the frame's original compressed scanlines and applicable
// palette/transparency/color chunks. The sink receives provisional evidence;
// commit only after this function validates the complete input and IEND.
template<class Sink>
ApngInfo extract_apng(std::span<const std::byte> input,Sink&& sink,Limits limits={}) {
    using namespace apng_detail;
    if(input.size()<signature.size()||input.size()>limits.max_input_bytes||
        !std::equal(signature.begin(),signature.end(),input.begin()))
        throw std::runtime_error("Invalid APNG signature or extent");
    ApngInfo info;
    std::array<std::byte,13> header{};
    std::vector<std::byte> prefix,encoded;
    std::optional<Frame> current;
    std::uint64_t sequence=0, emitted_bytes=0, compressed=0, default_bytes=0;
    std::uint32_t emitted=0;
    bool ihdr=false,actl=false,idat=false,idat_closed=false,uses_idat=false;
    bool palette=false,transparency=false;
    unsigned color=0,depth=0;
    std::size_t palette_entries=0;
    std::vector<std::array<char,4>> ancillary;
    const auto check_sequence=[&](std::span<const std::byte> d) {
        if(sequence>0xffffffffull || be(d,0)!=sequence++)
            throw std::runtime_error("APNG sequence number mismatch");
    };
    const auto finish=[&] {
        if(!current) return;
        if(!compressed||emitted>=info.frames) throw std::runtime_error("Missing APNG frame data");
        chunk(encoded,"IEND",{},limits.max_input_bytes);
        if(emitted_bytes>limits.max_input_bytes || encoded.size()>limits.max_input_bytes-emitted_bytes)
            throw std::runtime_error("APNG cumulative reconstruction budget exceeded");
        emitted_bytes+=encoded.size();
        sink(info,emitted,*current,std::span<const std::byte>(encoded));
        ++emitted;
        current.reset();
        encoded.clear();
        compressed=0;
    };
    std::size_t pos=signature.size();
    while(pos<input.size()) {
        if(input.size()-pos<12) throw std::runtime_error("Truncated PNG chunk");
        const auto length=be(input,pos);
        if(length>0x7fffffffu || length>input.size()-pos-12)
            throw std::runtime_error("PNG chunk exceeds input");
        const auto kind=std::string_view(reinterpret_cast<const char*>(input.data()+pos+4),4);
        if(!type_valid(kind)||crc(input.subspan(pos+4,4ull+length))!=be(input,pos+8ull+length))
            throw std::runtime_error("PNG chunk type or CRC mismatch");
        const auto data=input.subspan(pos+8,length);
        const auto whole=input.subspan(pos,12ull+length);
        pos+=12ull+length;
        if(!ihdr && kind!="IHDR") throw std::runtime_error("PNG IHDR must be first");
        if(idat && kind!="IDAT") idat_closed=true;
        if(kind=="IHDR") {
            if(ihdr||length!=13) throw std::runtime_error("Invalid PNG IHDR");
            std::copy(data.begin(),data.end(),header.begin());
            info.width=be(data,0);info.height=be(data,4);
            static_cast<void>(pixels(info.width,info.height,limits));
            depth=be(data,8,1);color=be(data,9,1);
            if(!valid_depth(depth,color)||be(data,10,1)||be(data,11,1)||be(data,12,1)>1)
                throw std::runtime_error("Invalid PNG sample format");
            ihdr=true;
        } else if(kind=="acTL") {
            if(actl||idat||length!=8) throw std::runtime_error("Invalid APNG acTL");
            info.frames=be(data,0);info.plays=be(data,4);
            if(!info.frames||info.frames>limits.max_frames||
                pixels(info.width,info.height,limits)>limits.max_total_pixels/info.frames)
                throw std::runtime_error("APNG frame count or work exceeds policy");
            actl=true;
        } else if(kind=="fcTL") {
            if(!actl||length!=26) throw std::runtime_error("Invalid APNG fcTL");
            check_sequence(data);
            finish();
            if(emitted>=info.frames) throw std::runtime_error("Unexpected APNG frame");
            const Rect rect{be(data,12),be(data,16),be(data,4),be(data,8)};
            if(!rect.width||!rect.height||rect.x>=info.width||rect.y>=info.height||
                rect.width>info.width-rect.x||rect.height>info.height-rect.y)
                throw std::runtime_error("APNG frame rectangle out of range");
            uses_idat=!idat;
            if(uses_idat && (emitted||rect.x||rect.y||rect.width!=info.width||rect.height!=info.height))
                throw std::runtime_error("APNG default frame must cover canvas");
            if(!emitted) info.default_is_frame=uses_idat;
            const auto den=be(data,22,2),disposal=be(data,24,1),blend=be(data,25,1);
            if(disposal>2||blend>1) throw std::runtime_error("Invalid APNG blend or disposal");
            current=Frame{rect,{be(data,20,2),den?den:100u},blend?Blend::over:Blend::source,
                disposal==2&&emitted?Disposal::previous:
                disposal?Disposal::background:Disposal::keep,{}};
            // Palette/color chunks may legally follow the first fcTL.
            // Delay construction until the first frame-data chunk.
        } else if(kind=="IDAT"||kind=="fdAT") {
            if(kind=="IDAT") {
                if(idat_closed||!actl||(color==3&&!palette)|| (current&&!uses_idat))
                    throw std::runtime_error("Unexpected APNG IDAT");
                idat=true;
                default_bytes+=length;
                if(!current) continue; // Default fallback is not an animation frame.
            } else {
                if(!idat||!current||uses_idat||length<4)
                    throw std::runtime_error("Unexpected APNG fdAT");
                check_sequence(data);
            }
            if(encoded.empty()) {
                append(encoded,signature,limits.max_input_bytes);
                auto local_header=header;
                put(local_header,0,current->rect.width);
                put(local_header,4,current->rect.height);
                chunk(encoded,"IHDR",local_header,limits.max_input_bytes);
                append(encoded,prefix,limits.max_input_bytes);
            }
            const auto scanlines=kind=="fdAT"?data.subspan(4):data;
            compressed+=scanlines.size();
            chunk(encoded,"IDAT",scanlines,limits.max_input_bytes);
        } else if(kind=="IEND") {
            if(length||!idat||!default_bytes||!actl||pos!=input.size())
                throw std::runtime_error("Invalid APNG IEND");
            finish();
            if(emitted!=info.frames) throw std::runtime_error("APNG frame count mismatch");
            return info;
        } else if(kind=="PLTE"||kind=="tRNS"||kind=="iCCP"||kind=="sRGB"||
                  kind=="gAMA"||kind=="cHRM"||kind=="sBIT"||kind=="cICP") {
            if(idat) throw std::runtime_error("Late PNG palette or color chunk");
            const std::array<char,4> type{kind[0],kind[1],kind[2],kind[3]};
            if(std::find(ancillary.begin(),ancillary.end(),type)!=ancillary.end())
                throw std::runtime_error("Duplicate PNG palette or color chunk");
            ancillary.push_back(type);
            if(kind=="PLTE") {
                if(color==0||color==4||!length||length%3||length>768||transparency)
                    throw std::runtime_error("Invalid PNG palette");
                palette_entries=length/3;
                if(color==3&&palette_entries>(std::size_t{1}<<depth)) throw std::runtime_error("Oversized PNG palette");
                palette=true;
            } else if(kind=="tRNS") {
                if((color==0&&length!=2)||(color==2&&length!=6)||
                    (color==3&&(!palette||!length||length>palette_entries))||color==4||color==6)
                    throw std::runtime_error("Invalid PNG transparency");
                transparency=true;
            }
            append(prefix,whole,limits.max_input_bytes);
        } else if(kind[0]>='A'&&kind[0]<='Z') {
            throw std::runtime_error("Unsupported critical PNG chunk");
        }
    }
    throw std::runtime_error("Missing APNG IEND");
}

// The pixel decoder must return exactly one straight RGBA16 patch with the
// requested dimensions. Color-space interpretation belongs to that decoder.
template<class Decode,class Sink>
ApngInfo decode_apng(std::span<const std::byte> input,Decode&& decode,Sink&& sink,Limits limits={}) {
    std::optional<Compositor> compositor;
    return extract_apng(input,[&](const ApngInfo& info,std::uint32_t index,const Frame& f,
                                   std::span<const std::byte> encoded) {
        if(!compositor) compositor.emplace(info.width,info.height,Pixel{},limits);
        if(compositor->count()!=index) throw std::runtime_error("APNG frame index mismatch");
        const auto patch=decode(encoded,f.rect.width,f.rect.height);
        compositor->push(f,patch,sink);
    },limits);
}
} // namespace media::sequence
