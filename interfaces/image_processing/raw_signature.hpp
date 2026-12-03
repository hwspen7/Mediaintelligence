#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <string_view>
namespace media {
// A bounded content classifier, not a decoder. TIFF-based RAW must be routed
// before WIC can mistake a reduced preview IFD for the actual photograph.
inline bool is_raw_candidate(std::span<const std::byte> input){
    if(input.empty())return false;
    const std::string_view bytes(reinterpret_cast<const char*>(input.data()),input.size());
    const auto has=[&](std::size_t offset,std::string_view value){
        return offset<=bytes.size()&&value.size()<=bytes.size()-offset&&bytes.substr(offset,value.size())==value;
    };
    const auto octet=[&](std::size_t at){return std::to_integer<std::uint32_t>(input[at]);};
    if(has(0,"FUJIFILMCCD-RAW")||has(0,"FOVb")||has(6,"HEAPCCDR")||
       has(0,std::string_view("\0MRM",4))||has(0,std::string_view("IIRO",4))||
       has(0,std::string_view("MMOR",4))||has(0,std::string_view("IIRS",4))||
       has(0,std::string_view("IIU\0",4)))return true;
    if(has(4,"ftyp")&&input.size()>=16){
        const auto size=(octet(0)<<24)|(octet(1)<<16)|(octet(2)<<8)|octet(3);
        if(size>=16&&size<=input.size()&&size<=4096){
            if(has(8,"crx ")||has(8,"cr3 "))return true;
            for(std::size_t at=16;at+4<=size;at+=4)
                if(has(at,"crx ")||has(at,"cr3 "))return true;
        }
    }
    const bool classic_le=has(0,std::string_view("II\x2a\0",4));
    const bool classic_be=has(0,std::string_view("MM\0\x2a",4));
    const bool big_le=has(0,std::string_view("II\x2b\0",4));
    const bool big_be=has(0,std::string_view("MM\0\x2b",4));
    if(!classic_le&&!classic_be&&!big_le&&!big_be)return false;
    const bool little=classic_le||big_le,big=big_le||big_be;
    if(!big&&has(8,std::string_view("CR\x02\0",4)))return true;
    const auto read=[&](std::uint64_t at,unsigned count){
        if(at>input.size()||count>input.size()-at)throw std::invalid_argument("Invalid TIFF/RAW metadata extent");
        std::uint64_t value{};
        for(unsigned i=0;i<count;++i)value=(value<<8)|octet(static_cast<std::size_t>(at+(little?count-1-i:i)));
        return value;
    };
    if(big&&(read(4,2)!=8||read(6,2)!=0))throw std::invalid_argument("Invalid BigTIFF header");
    const unsigned offset_size=big?8u:4u,count_size=big?8u:2u,entry_size=big?20u:12u;
    std::array<std::uint64_t,128> pending{};
    std::size_t used=0,at=0;
    const auto enqueue=[&](std::uint64_t offset){
        if(!offset)return;
        for(std::size_t i=0;i<used;++i)if(pending[i]==offset)return;
        if(used==pending.size())throw std::invalid_argument("TIFF/RAW directory budget exceeded");
        pending[used++]=offset;
    };
    enqueue(read(big?8u:4u,offset_size));
    std::uint64_t entries_seen=0;
    while(at<used){
        const auto offset=pending[at++];
        if(offset<(big?16u:8u))throw std::invalid_argument("Invalid TIFF/RAW directory offset");
        const auto count=read(offset,count_size);
        if(count>4096||entries_seen+count>16384)throw std::invalid_argument("TIFF/RAW metadata budget exceeded");
        entries_seen+=count;
        const auto first=offset+count_size;
        const auto entry_bytes=count*entry_size;
        if(first>input.size()||entry_bytes>input.size()-first||offset_size>input.size()-first-entry_bytes)
            throw std::invalid_argument("Truncated TIFF/RAW directory");
        const auto next=first+entry_bytes;
        for(auto pos=first;pos<next;pos+=entry_size){
            const auto tag=read(pos,2),type=read(pos+2,2),length=read(pos+4,offset_size);
            const auto value=pos+4+offset_size;
            if(tag==50706||tag==33421||tag==33422||tag==50710)return true;
            if(tag==262&&type==3&&length==1){
                const auto photometric=read(value,2);
                if(photometric==32803||photometric==34892)return true;
            }
            if(tag==330&&length){
                const unsigned element=type==4||type==13?4u:big&&(type==16||type==18)?8u:0u;
                if(!element||length>128)throw std::invalid_argument("Invalid TIFF/RAW SubIFD table");
                const auto table=length*element<=offset_size?value:read(value,offset_size);
                if(table>input.size()||length*element>input.size()-table)throw std::invalid_argument("Truncated TIFF/RAW SubIFD table");
                for(std::uint64_t i=0;i<length;++i)enqueue(read(table+element*i,element));
            }
        }
        enqueue(read(next,offset_size));
    }
    return false;
}
}
