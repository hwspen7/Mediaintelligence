#pragma once
#include "video_stream.hpp"
#include "extended_input.hpp"
#include <wrl/client.h>
namespace media_worker {
struct ExtendedStream {
    Microsoft::WRL::ComPtr<IStream> value;
    std::uint64_t length{};
    static int read(void* opaque,std::uint8_t* out,int requested){
        if(requested<=0)return AVERROR(EINVAL);
        auto& self=*static_cast<ExtendedStream*>(opaque);
        ULONG actual{};
        if(FAILED(self.value->Read(out,static_cast<ULONG>(requested),&actual)))return AVERROR(EIO);
        if(actual>static_cast<ULONG>(requested))return AVERROR(EIO);
        return actual?static_cast<int>(actual):AVERROR_EOF;
    }
    static std::int64_t seek(void* opaque,std::int64_t offset,int mode){
        auto& self=*static_cast<ExtendedStream*>(opaque);
        if(mode&AVSEEK_SIZE)return static_cast<std::int64_t>(self.length);
        mode&=~AVSEEK_FORCE;
        if(mode!=SEEK_SET&&mode!=SEEK_CUR&&mode!=SEEK_END)return AVERROR(EINVAL);
        LARGE_INTEGER movement{};movement.QuadPart=offset;ULARGE_INTEGER position{};
        if(FAILED(self.value->Seek(movement,static_cast<DWORD>(mode),&position)))return AVERROR(EINVAL);
        return static_cast<std::int64_t>(position.QuadPart);
    }
};
}
