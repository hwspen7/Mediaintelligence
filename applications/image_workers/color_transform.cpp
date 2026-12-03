#include "color_transform.hpp"
#include <wrl/client.h>
#include <propidl.h>
#include <stdexcept>
#include <vector>
#include <cmath>
#include <initializer_list>
namespace media_worker {
namespace {
struct Profile{cmsHPROFILE value{};~Profile(){if(value)cmsCloseProfile(value);}};
struct Curve{cmsToneCurve* value{};~Curve(){if(value)cmsFreeToneCurve(value);}};
}
LinearColorTransform::LinearColorTransform(std::span<const std::byte> bytes){
    if(bytes.empty()||bytes.size()>16u*1024*1024)throw std::invalid_argument("ICC profile exceeds budget");
    Profile source{cmsOpenProfileFromMem(bytes.data(),static_cast<cmsUInt32Number>(bytes.size()))};
    if(!source.value||cmsGetColorSpace(source.value)!=cmsSigRgbData)throw std::runtime_error("Invalid or non-RGB ICC profile");
    cmsCIExyY white{.3127,.3290,1.};
    cmsCIExyYTRIPLE primaries{{.64,.33,1.},{.30,.60,1.},{.15,.06,1.}};
    Curve linear{cmsBuildGamma(nullptr,1.)};if(!linear.value)throw std::bad_alloc();
    cmsToneCurve* curves[]{linear.value,linear.value,linear.value};
    Profile target{cmsCreateRGBProfile(&white,&primaries,curves)};
    if(!target.value)throw std::runtime_error("Create linear sRGB profile failed");
    transform_=cmsCreateTransform(source.value,TYPE_RGB_DBL,target.value,TYPE_RGB_DBL,
        INTENT_RELATIVE_COLORIMETRIC,cmsFLAGS_NOOPTIMIZE|cmsFLAGS_NOCACHE);
    if(!transform_)throw std::runtime_error("ICC transform unavailable");
}
LinearColorTransform::~LinearColorTransform(){if(transform_)cmsDeleteTransform(transform_);}
void LinearColorTransform::apply(std::array<double,4>& values)const{
    std::array<double,3> result{};
    cmsDoTransform(transform_,values.data(),result.data(),1);
    for(unsigned c=0;c<3;++c){
        if(!std::isfinite(result[c]))throw std::runtime_error("Non-finite ICC result");
        values[c]=result[c];
    }
}
std::unique_ptr<LinearColorTransform> make_wic_color_transform(IWICBitmapFrameDecode* frame){
    UINT count{};
    if(FAILED(frame->GetColorContexts(0,nullptr,&count))||!count||count>8)throw std::runtime_error("Embedded ICC profile unavailable");
    Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(factory.GetAddressOf()))))
        throw std::runtime_error("Create ICC factory failed");
    std::vector<Microsoft::WRL::ComPtr<IWICColorContext>> owned(count);
    std::vector<IWICColorContext*> contexts(count);
    for(UINT i=0;i<count;++i){
        if(FAILED(factory->CreateColorContext(owned[i].GetAddressOf())))throw std::runtime_error("Create ICC context failed");
        contexts[i]=owned[i].Get();
    }
    UINT actual{};
    if(FAILED(frame->GetColorContexts(count,contexts.data(),&actual))||actual>count)throw std::runtime_error("Read embedded ICC contexts failed");
    for(UINT i=0;i<actual;++i){
        WICColorContextType type{};
        if(FAILED(contexts[i]->GetType(&type))||type!=WICColorContextProfile)continue;
        UINT bytes{};
        if(FAILED(contexts[i]->GetProfileBytes(0,nullptr,&bytes))||!bytes||bytes>16u*1024*1024)
            throw std::runtime_error("Invalid embedded ICC size");
        std::vector<std::byte> profile(bytes);
        UINT returned{};
        if(FAILED(contexts[i]->GetProfileBytes(bytes,reinterpret_cast<BYTE*>(profile.data()),&returned))||returned!=bytes)
            throw std::runtime_error("Incomplete ICC profile");
        return std::make_unique<LinearColorTransform>(profile);
    }
    throw std::runtime_error("No embedded RGB ICC profile");
}
unsigned wic_orientation(IWICBitmapFrameDecode* frame){
    Microsoft::WRL::ComPtr<IWICMetadataQueryReader> reader;
    if(FAILED(frame->GetMetadataQueryReader(reader.GetAddressOf())))return 0;
    for(const auto* query:{L"/app1/ifd/{ushort=274}",L"/ifd/{ushort=274}",L"/eXIf/ifd/{ushort=274}"}){
        PROPVARIANT value{};const auto status=reader->GetMetadataByName(query,&value);
        const auto orientation=value.vt==VT_UI2?static_cast<unsigned>(value.uiVal):value.vt==VT_UI4?value.ulVal:0u;
        PropVariantClear(&value);
        if(SUCCEEDED(status)&&orientation>=1&&orientation<=8)return static_cast<unsigned>(orientation);
    }
    return 0;
}
}
