#pragma once
#include "image_processing/bmp_decode.hpp"
#include "color_management/icc_profile.hpp"
#include "image_processing/high_precision_color.hpp"
#include <wincodec.h>
#include <propvarutil.h>
#include <wrl/client.h>
#include <vector>
#include <string>

namespace media_worker::managed {
using Microsoft::WRL::ComPtr;
inline void check(HRESULT hr,const char* message){
    if(FAILED(hr))throw std::runtime_error(std::string(message)+" (HRESULT "+
        std::to_string(static_cast<unsigned long>(hr))+")");
}
inline unsigned orientation(IWICBitmapFrameDecode* frame,bool jpeg,bool tiff){
    if(!jpeg&&!tiff)return 1;
    ComPtr<IWICMetadataQueryReader> reader;
    const auto status=frame->GetMetadataQueryReader(reader.GetAddressOf());
    if(status==WINCODEC_ERR_UNSUPPORTEDOPERATION||status==WINCODEC_ERR_PROPERTYNOTFOUND)return 1;
    check(status,"Read orientation metadata");
    PROPVARIANT v{};PropVariantInit(&v);
    struct Guard{PROPVARIANT* value;~Guard(){PropVariantClear(value);}} guard{&v};
    const auto result=reader->GetMetadataByName(jpeg?L"/app1/ifd/{ushort=274}":L"/ifd/{ushort=274}",&v);
    if(result==WINCODEC_ERR_PROPERTYNOTFOUND)return 1;
    check(result,"Read EXIF orientation");
    if(v.vt!=VT_UI2||v.uiVal<1||v.uiVal>8)throw std::runtime_error("Invalid EXIF orientation");
    return v.uiVal;
}
inline ComPtr<IWICColorContext> source_context(IWICImagingFactory* factory,IWICBitmapFrameDecode* frame){
    UINT count=0;
    check(frame->GetColorContexts(0,nullptr,&count),"Read embedded color context count");
    if(!count||count>8)throw std::runtime_error("Explicit supported source color context required");
    std::vector<ComPtr<IWICColorContext>> contexts(count);
    std::vector<IWICColorContext*> raw(count);
    for(UINT i=0;i<count;++i){
        check(factory->CreateColorContext(contexts[i].GetAddressOf()),"Allocate source color context");
        raw[i]=contexts[i].Get();
    }
    UINT actual=0;
    check(frame->GetColorContexts(count,raw.data(),&actual),"Read embedded color contexts");
    if(actual!=count)throw std::runtime_error("Color context count changed");
    ComPtr<IWICColorContext> profile,exif;
    for(auto& context:contexts){
        WICColorContextType kind{};
        check(context->GetType(&kind),"Read color context type");
        if(kind==WICColorContextProfile){
            if(profile)throw std::runtime_error("Ambiguous embedded ICC profiles");
            UINT bytes=0,got=0;
            check(context->GetProfileBytes(0,nullptr,&bytes),"Read ICC size");
            if(bytes<132||bytes>4u*1024u*1024u)throw std::runtime_error("ICC profile extent exceeds policy");
            std::vector<std::byte> data(bytes);
            check(context->GetProfileBytes(bytes,reinterpret_cast<BYTE*>(data.data()),&got),"Read ICC profile");
            if(got!=bytes)throw std::runtime_error("ICC profile size changed");
            const auto info=media::color::validate_icc(data);
            if(!media::color::signature_is(info.color_space,"RGB ")&&
                !media::color::signature_is(info.color_space,"CMYK")&&
                !media::color::signature_is(info.color_space,"GRAY"))
                throw std::runtime_error("Unsupported ICC source color model");
            profile=context;
        }else if(kind==WICColorContextExifColorSpace){
            UINT space=0;
            check(context->GetExifColorSpace(&space),"Read EXIF color space");
            if(space==1||space==2){
                if(exif)throw std::runtime_error("Ambiguous EXIF color contexts");
                exif=context;
            }
        }
    }
    if(profile)return profile;
    if(exif)return exif;
    throw std::runtime_error("No supported embedded color context");
}

inline media::DecodedDimensions convert(IWICImagingFactory* factory,IWICBitmapFrameDecode* frame,
    unsigned w,unsigned h,bool jpeg,bool tiff,std::span<std::byte> output){
    const auto pixels=static_cast<std::uint64_t>(w)*h;
    if(!w||!h||w>8192||h>8192||pixels>4ull*1024*1024||pixels*3>output.size())
        throw std::runtime_error("Color-managed raster budget exceeded");
    auto source=source_context(factory,frame);
    ComPtr<IWICColorContext> destination;
    check(factory->CreateColorContext(destination.GetAddressOf()),"Create sRGB destination");
    // The EXIF value 1 denotes sRGB. Do not silently use the user's
    // installed monitor profile or infer an unknown source profile.
    check(destination->InitializeFromExifColorSpace(1),"Initialize sRGB destination");
    ComPtr<IWICColorTransform> transform;
    check(factory->CreateColorTransformer(transform.GetAddressOf()),"Create ICC transform");
    check(transform->Initialize(frame,source.Get(),destination.Get(),GUID_WICPixelFormat64bppRGBA),
        "Initialize embedded color transform");
    std::vector<std::uint16_t> rgba(static_cast<std::size_t>(pixels)*4);
    check(transform->CopyPixels(nullptr,w*8,static_cast<UINT>(pixels*8),
        reinterpret_cast<BYTE*>(rgba.data())),"Convert source to sRGB16 RGBA");
    const auto orient=orientation(frame,jpeg,tiff);
    const auto size=media::color::oriented_geometry(w,h,orient);
    const auto encode=[](double linear){
        const auto v=linear<=.0031308?12.92*linear:1.055*std::pow(linear,1./2.4)-.055;
        return static_cast<std::byte>(static_cast<unsigned>(std::lround(std::clamp(v,0.,1.)*255)));
    };
    for(unsigned y=0;y<size.height;++y)for(unsigned x=0;x<size.width;++x){
        const auto xy=media::color::source_coordinate(x,y,w,h,orient);
        const auto src=(static_cast<std::size_t>(xy[1])*w+xy[0])*4;
        const auto dst=(static_cast<std::size_t>(y)*size.width+x)*3;
        const double alpha=static_cast<double>(rgba[src+3])/65535.;
        for(unsigned c=0;c<3;++c){
            const double v=static_cast<double>(rgba[src+c])/65535.;
            output[dst+c]=encode(media::color::srgb_linear(v)*alpha+1.-alpha);
        }
    }
    return {size.width,size.height,static_cast<std::size_t>(pixels*3)};
}
}
