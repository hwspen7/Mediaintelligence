#pragma once
#include "image_processing/bmp_decode.hpp"
#include "color_management/icc_profile.hpp"
#include "image_processing/high_precision_color.hpp"
#ifdef MEDIA_PROFESSIONAL_CODECS
#include "color_management/lcms_transform.hpp"
#endif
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
inline ComPtr<IWICColorContext> source_context(IWICImagingFactory* factory,IWICBitmapFrameDecode* frame,bool allow_missing=false){
    UINT count=0;
    check(frame->GetColorContexts(0,nullptr,&count),"Read embedded color context count");
    if(!count&&allow_missing)return {};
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

#ifdef MEDIA_PROFESSIONAL_CODECS
inline media::DecodedDimensions convert_lcms(IWICImagingFactory* factory,IWICBitmapFrameDecode* frame,
    IWICColorContext* source,unsigned w,unsigned h,bool jpeg,bool tiff,std::span<std::byte> output,std::span<double> precise={}){
    UINT bytes=0,got=0;
    check(source->GetProfileBytes(0,nullptr,&bytes),"Read ICC profile size");
    if(bytes<132||bytes>4u*1024u*1024u)throw std::runtime_error("ICC profile size exceeds policy");
    std::vector<std::byte> profile(bytes);
    check(source->GetProfileBytes(bytes,reinterpret_cast<BYTE*>(profile.data()),&got),"Read ICC profile");
    if(got!=bytes)throw std::runtime_error("ICC profile changed");
    const auto info=media::color::validate_icc(profile);
    const auto model=media::color::signature_is(info.color_space,"RGB ")?media::color::Model::rgb:
        media::color::signature_is(info.color_space,"GRAY")?media::color::Model::gray:media::color::Model::cmyk;
    const unsigned n=media::color::channels(model);
    media::color::LcmsTransform transform(profile,model);
    // RGB uses straight RGBA16 to preserve alpha. CMYK uses original
    // device-channel samples, not an already converted RGB representation.
    ComPtr<IWICFormatConverter> converter;
    check(factory->CreateFormatConverter(converter.GetAddressOf()),"Create device sample converter");
    const auto format=model==media::color::Model::cmyk?GUID_WICPixelFormat64bppCMYK:
        model==media::color::Model::gray?GUID_WICPixelFormat16bppGray:GUID_WICPixelFormat64bppRGBA;
    WICPixelFormatGUID native{};
    check(frame->GetPixelFormat(&native),"Read native pixel format");
    // Do not convert an RGB or CMYK image to a gray device space implicitly.
    if(model==media::color::Model::gray&&native!=GUID_WICPixelFormat8bppGray&&
        native!=GUID_WICPixelFormat16bppGray&&native!=GUID_WICPixelFormatBlackWhite&&
        native!=GUID_WICPixelFormat2bppGray&&native!=GUID_WICPixelFormat4bppGray)
        throw std::runtime_error("Gray ICC requires a native grayscale source");
    if(model==media::color::Model::cmyk&&native!=GUID_WICPixelFormat32bppCMYK&&
        native!=GUID_WICPixelFormat64bppCMYK)
        throw std::runtime_error("CMYK ICC requires a native CMYK source");
    check(converter->Initialize(frame,format,WICBitmapDitherTypeNone,nullptr,0.,WICBitmapPaletteTypeCustom),
        "Convert native ICC device samples");
    const auto orient=orientation(frame,jpeg,tiff);
    const auto size=media::color::oriented_geometry(w,h,orient);
    const unsigned storage=model==media::color::Model::rgb?4u:n;
    std::vector<std::uint16_t> row(static_cast<std::size_t>(w)*storage),samples(static_cast<std::size_t>(w)*n);
    std::vector<double> mapped(static_cast<std::size_t>(w)*3);
    const auto encode=[](double linear){
        const auto v=linear<=.0031308?12.92*linear:1.055*std::pow(linear,1./2.4)-.055;
        return static_cast<std::byte>(static_cast<unsigned>(std::lround(std::clamp(v,0.,1.)*255)));
    };
    // Invert the EXIF destination-to-source mapping with direct integer coordinates.
    for(unsigned y=0;y<h;++y){
        WICRect rect{0,static_cast<INT>(y),static_cast<INT>(w),1};
        check(converter->CopyPixels(&rect,w*storage*2,w*storage*2,reinterpret_cast<BYTE*>(row.data())),
            "Read native ICC device row");
        for(unsigned x=0;x<w;++x)for(unsigned c=0;c<n;++c)
            samples[static_cast<std::size_t>(x)*n+c]=row[static_cast<std::size_t>(x)*storage+c];
        transform.convert(samples,mapped);
        for(unsigned x=0;x<w;++x){
            const auto dest=[&]()->std::array<unsigned,2>{
                switch(orient){
                    case 1:return {x,y};case 2:return {w-1-x,y};
                    case 3:return {w-1-x,h-1-y};case 4:return {x,h-1-y};
                    case 5:return {y,x};case 6:return {h-1-y,x};
                    case 7:return {h-1-y,w-1-x};case 8:return {y,w-1-x};
                    default:throw std::runtime_error("Invalid ICC orientation");
                }
            }();
            const auto at=(static_cast<std::size_t>(dest[1])*size.width+dest[0])*3;
            const auto alpha=model==media::color::Model::rgb?
                static_cast<double>(row[static_cast<std::size_t>(x)*4+3])/65535.:1.;
            for(unsigned c=0;c<3;++c){
                const auto v=std::clamp(mapped[static_cast<std::size_t>(x)*3+c],0.,1.);
                if(!precise.empty())precise[(at/3)*4+c]=v;
                if(!output.empty())output[at+c]=encode(media::color::srgb_linear(v)*alpha+1.-alpha);
            }
            if(!precise.empty())precise[(at/3)*4+3]=alpha;
        }
    }
    return {size.width,size.height,static_cast<std::size_t>(w)*h*3};
}
#endif
inline media::DecodedDimensions convert(IWICImagingFactory* factory,IWICBitmapFrameDecode* frame,
    unsigned w,unsigned h,bool jpeg,bool tiff,std::span<std::byte> output,std::span<double> precise={},bool allow_missing=false,unsigned* domain=nullptr,
    std::span<const std::byte> embedded_profile={}){
    const auto pixels=static_cast<std::uint64_t>(w)*h;
    if(!media::valid_analysis_geometry(w,h)||(!output.empty()&&pixels*3>output.size())||
        (!precise.empty()&&pixels*4!=precise.size())||(output.empty()&&precise.empty()))
        throw std::runtime_error("Color-managed raster budget exceeded");
    ComPtr<IWICColorContext> source;
    if(!embedded_profile.empty()){
        // Container-authenticated ICC bytes take precedence over optional WIC metadata exposure.
        if(embedded_profile.size()<132||embedded_profile.size()>4u*1024u*1024u)
            throw std::runtime_error("Embedded ICC profile extent");
        const auto info=media::color::validate_icc(embedded_profile);
        if(!media::color::signature_is(info.color_space,"RGB ")&&
            !media::color::signature_is(info.color_space,"GRAY")&&
            !media::color::signature_is(info.color_space,"CMYK"))
            throw std::runtime_error("Unsupported embedded ICC model");
        check(factory->CreateColorContext(source.GetAddressOf()),"Create container ICC context");
        check(source->InitializeFromMemory(reinterpret_cast<const BYTE*>(embedded_profile.data()),
            static_cast<UINT>(embedded_profile.size())),"Initialize container ICC context");
    }else source=source_context(factory,frame,allow_missing);
    WICColorContextType kind{};
    if(source)check(source->GetType(&kind),"Read source color type");
    if(domain)*domain=!source?6u:kind==WICColorContextProfile?1u:5u;
#ifdef MEDIA_PROFESSIONAL_CODECS
    if(source&&kind==WICColorContextProfile)return convert_lcms(factory,frame,source.Get(),w,h,jpeg,tiff,output,precise);
#endif
    ComPtr<IWICColorContext> destination;
    check(factory->CreateColorContext(destination.GetAddressOf()),"Create sRGB destination");
    // The EXIF value 1 denotes sRGB. Do not silently use the user's
    // installed monitor profile or infer an unknown source profile.
    check(destination->InitializeFromExifColorSpace(1),"Initialize sRGB destination");
    ComPtr<IWICBitmapSource> converted;
    if(source){
        ComPtr<IWICColorTransform> transform;
        check(factory->CreateColorTransformer(transform.GetAddressOf()),"Create ICC transform");
        check(transform->Initialize(frame,source.Get(),destination.Get(),GUID_WICPixelFormat64bppRGBA),
            "Initialize embedded color transform");
        check(transform.As(&converted),"Read color-transformed source");
    }else{
        WICPixelFormatGUID native{};
        check(frame->GetPixelFormat(&native),"Read untagged source format");
        if(native==GUID_WICPixelFormat32bppCMYK||native==GUID_WICPixelFormat64bppCMYK)
            throw std::runtime_error("Untagged CMYK requires an explicit source profile");
        ComPtr<IWICFormatConverter> converter;
        check(factory->CreateFormatConverter(converter.GetAddressOf()),"Create untagged RGB converter");
        check(converter->Initialize(frame,GUID_WICPixelFormat64bppRGBA,WICBitmapDitherTypeNone,nullptr,0.,WICBitmapPaletteTypeCustom),
            "Convert untagged source under explicit sRGB assumption");
        check(converter.As(&converted),"Read assumed sRGB source");
    }
    std::vector<std::uint16_t> rgba(static_cast<std::size_t>(w)*4);
    const auto orient=orientation(frame,jpeg,tiff);
    const auto size=media::color::oriented_geometry(w,h,orient);
    const auto encode=[](double linear){
        const auto v=linear<=.0031308?12.92*linear:1.055*std::pow(linear,1./2.4)-.055;
        return static_cast<std::byte>(static_cast<unsigned>(std::lround(std::clamp(v,0.,1.)*255)));
    };
    for(unsigned y=0;y<h;++y){
        const WICRect rect{0,static_cast<INT>(y),static_cast<INT>(w),1};
        check(converted->CopyPixels(&rect,w*8,w*8,reinterpret_cast<BYTE*>(rgba.data())),
            "Convert source row to sRGB16 RGBA");
        for(unsigned x=0;x<w;++x){
            const auto dest=[&]()->std::array<unsigned,2>{
                switch(orient){
                    case 1:return {x,y};case 2:return {w-1-x,y};
                    case 3:return {w-1-x,h-1-y};case 4:return {x,h-1-y};
                    case 5:return {y,x};case 6:return {h-1-y,x};
                    case 7:return {h-1-y,w-1-x};case 8:return {y,w-1-x};
                    default:throw std::runtime_error("Invalid ICC orientation");
                }
            }();
            const auto src=static_cast<std::size_t>(x)*4;
            const auto dst=(static_cast<std::size_t>(dest[1])*size.width+dest[0])*3;
            const double alpha=static_cast<double>(rgba[src+3])/65535.;
            for(unsigned k=0;k<3;++k){
                const double v=static_cast<double>(rgba[src+k])/65535.;
                if(!precise.empty())precise[(dst/3)*4+k]=v;
                if(!output.empty())output[dst+k]=encode(media::color::srgb_linear(v)*alpha+1.-alpha);
            }
            if(!precise.empty())precise[(dst/3)*4+3]=alpha;
        }
    }
    return {size.width,size.height,static_cast<std::size_t>(pixels*3)};
}
}
