#pragma once
#include <wincodec.h>
#include <wrl/client.h>
#include <propidl.h>
#include <initializer_list>
namespace media_worker {
inline unsigned wic_orientation(IWICBitmapFrameDecode* frame){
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
inline WICBitmapTransformOptions wic_transform(unsigned orientation){
    switch(orientation){
        case 2:return WICBitmapTransformFlipHorizontal;
        case 3:return WICBitmapTransformRotate180;
        case 4:return WICBitmapTransformFlipVertical;
        case 5:return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90|WICBitmapTransformFlipHorizontal);
        case 6:return WICBitmapTransformRotate90;
        case 7:return static_cast<WICBitmapTransformOptions>(WICBitmapTransformRotate90|WICBitmapTransformFlipVertical);
        case 8:return WICBitmapTransformRotate270;
        default:return WICBitmapTransformRotate0;
    }
}
}
