#pragma once
#include "image_processing/bmp_decode.hpp"
#include <d2d1_3.h>
#include <d3d11.h>
#include <shlwapi.h>
#include <xmllite.h>
#include <wrl/client.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace media_worker::svg {
using Microsoft::WRL::ComPtr;
inline void check(HRESULT hr,const char* message){
    if(FAILED(hr))throw std::runtime_error(message);
}
struct Document {
    std::string xml;
    unsigned width{},height{};
};
inline bool allowed(std::wstring_view value,std::initializer_list<std::wstring_view> names){
    return std::find(names.begin(),names.end(),value)!=names.end();
}
inline std::string ascii(std::wstring_view value){
    std::string out;
    out.reserve(value.size());
    for(auto c:value){
        if(c<32||c>126)throw std::runtime_error("Unsupported SVG attribute encoding");
        out.push_back(static_cast<char>(c));
    }
    return out;
}
inline bool identifier(std::string_view value){
    if(value.empty()||value.size()>128)return false;
    const auto letter=[](char c){return (c>='A'&&c<='Z')||(c>='a'&&c<='z')||c=='_';};
    if(!letter(value.front()))return false;
    return std::all_of(value.begin()+1,value.end(),[&](char c){
        return letter(c)||(c>='0'&&c<='9')||c=='-'||c=='.';
    });
}
inline double dimension(std::string_view s){
    if(s.ends_with("px"))s.remove_suffix(2);
    double number{};
    const auto result=std::from_chars(s.data(),s.data()+s.size(),number);
    if(result.ec!=std::errc{}||result.ptr!=s.data()+s.size()||!std::isfinite(number)||
        number<=0||number>8192)throw std::runtime_error("SVG viewport exceeds policy");
    return number;
}
// Only a passive, finite subset supported by Direct2D. The original XML is
// never given to the renderer. CSS, text, external resources, nested SVG,
// use, filters, animation and scripts are rejected rather than ignored.
inline Document sanitize(std::span<const std::byte> input){
    if(input.empty()||input.size()>2u*1024u*1024u)
        throw std::runtime_error("SVG source exceeds policy");
    ComPtr<IStream> stream;
    stream.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(input.data()),static_cast<UINT>(input.size())));
    if(!stream)throw std::runtime_error("Cannot create SVG input stream");
    ComPtr<IXmlReader> reader;
    check(CreateXmlReader(__uuidof(IXmlReader),reinterpret_cast<void**>(reader.GetAddressOf()),nullptr),"Create SVG XML reader");
    check(reader->SetProperty(XmlReaderProperty_DtdProcessing,DtdProcessing_Prohibit),"Prohibit SVG DTD");
    check(reader->SetProperty(XmlReaderProperty_MaxElementDepth,32),"Limit SVG depth");
    check(reader->SetInput(stream.Get()),"Open SVG XML");
    Document result;
    std::vector<std::wstring> stack;
    std::set<std::string> ids,paint_ids,references;
    unsigned elements=0,attributes=0;
    bool root=false,closed=false;
    std::size_t value_bytes=0;
    const auto field=[&](auto method){
        const wchar_t* text=nullptr;UINT size=0;
        check((reader.Get()->*method)(&text,&size),"Read SVG XML field");
        return std::wstring(text?text:L"",size);
    };
    XmlNodeType kind{};
    HRESULT status{};
    while((status=reader->Read(&kind))==S_OK){
        if(kind==XmlNodeType_Whitespace||kind==XmlNodeType_Comment||kind==XmlNodeType_XmlDeclaration)continue;
        if(kind==XmlNodeType_Element){
            const auto name=field(&IXmlReader::GetLocalName),ns=field(&IXmlReader::GetNamespaceUri);
            if(closed||++elements>8192||stack.size()>=32||ns!=L"http://www.w3.org/2000/svg"||
                !allowed(name,{L"svg",L"g",L"defs",L"path",L"rect",L"circle",L"ellipse",L"line",
                    L"polyline",L"polygon",L"linearGradient",L"radialGradient",L"stop",L"clipPath"}))
                throw std::runtime_error("Unsupported or excessive SVG element");
            const bool is_root=!root;
            if(is_root!=(name==L"svg"))throw std::runtime_error("SVG root or nested viewport invalid");
            if(is_root)root=true;
            if(name==L"stop"&&(stack.empty()||!allowed(stack.back(),{L"linearGradient",L"radialGradient"})))
                throw std::runtime_error("SVG stop outside gradient");
            const bool empty=reader->IsEmptyElement()!=FALSE;
            result.xml+="<"+ascii(name);
            if(is_root)result.xml+=" xmlns=\"http://www.w3.org/2000/svg\"";
            double w=0,h=0;
            HRESULT attr=reader->MoveToFirstAttribute();
            while(attr==S_OK){
                if(++attributes>65536)throw std::runtime_error("SVG attribute count exceeds policy");
                const auto key=field(&IXmlReader::GetLocalName);
                const auto ans=field(&IXmlReader::GetNamespaceUri);
                const auto value=field(&IXmlReader::GetValue);
                if(ans==L"http://www.w3.org/2000/xmlns/"){
                    if(key!=L"xmlns"||value!=L"http://www.w3.org/2000/svg")
                        throw std::runtime_error("Unsupported SVG namespace declaration");
                }else{
                    if(!ans.empty()||!allowed(key,{L"id",L"version",L"width",L"height",L"viewBox",L"preserveAspectRatio",
                        L"x",L"y",L"x1",L"x2",L"y1",L"y2",L"cx",L"cy",L"r",L"rx",L"ry",L"fx",L"fy",
                        L"d",L"points",L"transform",L"fill",L"fill-rule",L"fill-opacity",L"stroke",L"stroke-width",
                        L"stroke-opacity",L"stroke-linecap",L"stroke-linejoin",L"stroke-miterlimit",L"stroke-dasharray",
                        L"stroke-dashoffset",L"opacity",L"gradientUnits",L"gradientTransform",L"spreadMethod",
                        L"offset",L"stop-color",L"stop-opacity",L"clip-path",L"clip-rule",L"clipPathUnits"}))
                        throw std::runtime_error("Unsupported SVG attribute");
                    auto str=ascii(value);
                    if(str.size()>65536||value_bytes>2u*1024u*1024u-str.size())
                        throw std::runtime_error("SVG attribute extent exceeds policy");
                    value_bytes+=str.size();
                    if(key==L"id"){
                        if(!identifier(str)||!ids.insert(str).second)throw std::runtime_error("Invalid SVG ID");
                        if(allowed(name,{L"linearGradient",L"radialGradient",L"clipPath"}))paint_ids.insert(str);
                    }
                    if(str.find_first_of("\"'<>&\\;:@")!=std::string::npos)
                        throw std::runtime_error("Unsafe SVG attribute value");
                    const bool paint=allowed(key,{L"fill",L"stroke",L"stop-color",L"clip-path"});
                    const bool local_url=str.starts_with("url(#");
                    if(local_url||key==L"clip-path"){
                        if(key==L"clip-path"&&str=="none"){}
                        else{
                            if(!allowed(key,{L"fill",L"stroke",L"clip-path"})||!str.starts_with("url(#")||
                                !str.ends_with(")")||!identifier(std::string_view(str).substr(5,str.size()-6)))
                                throw std::runtime_error("Nonlocal SVG resource");
                            references.insert(str.substr(5,str.size()-6));
                            // No reference from a definition to another
                            // definition, preventing recursive paint/clip graphs.
                            if(std::any_of(stack.begin(),stack.end(),[](const auto& s){
                                return allowed(s,{L"defs",L"linearGradient",L"radialGradient",L"clipPath"});
                            })||allowed(name,{L"defs",L"linearGradient",L"radialGradient",L"clipPath"}))
                                throw std::runtime_error("Recursive SVG resource graph prohibited");
                        }
                    }
                    if(paint&&!local_url&&key!=L"clip-path"){
                        const auto valid_simple=std::all_of(str.begin(),str.end(),[](char ch){
                            return (ch>='a'&&ch<='z')||(ch>='A'&&ch<='Z')||
                                (ch>='0'&&ch<='9')||ch=='#'||ch==' '||ch==','||
                                ch=='.'||ch=='%'||ch=='('||ch==')';
                        });
                        const bool functional=str.starts_with("rgb(")&&str.ends_with(")")&&
                            std::all_of(str.begin()+4,str.end()-1,[](char ch){
                                return (ch>='0'&&ch<='9')||ch==' '||ch==','||ch=='.'||ch=='%';
                            });
                        if(str.empty()||!valid_simple||
                            ((str.find('(')!=std::string::npos||str.find(')')!=std::string::npos)&&!functional))
                            throw std::runtime_error("Unsupported SVG paint expression");
                    }
                    // Bound every numeric token, including path/transform
                    // coordinates and scientific notation.
                    for(std::size_t i=0;i<str.size();){
                        const char c=str[i];
                        if((c>='0'&&c<='9')||c=='.'||c=='-'||c=='+'){
                            const char* start=str.data()+i;
                            if(c=='+')++start;
                            double n{};
                            const auto parsed=std::from_chars(start,str.data()+str.size(),n);
                            if(parsed.ec==std::errc{}){
                                if(!std::isfinite(n)||std::abs(n)>1000000.)
                                    throw std::runtime_error("SVG numeric complexity exceeds policy");
                                i=static_cast<std::size_t>(parsed.ptr-str.data());continue;
                            }
                            if(parsed.ec==std::errc::result_out_of_range)
                                throw std::runtime_error("SVG number overflow");
                        }
                        ++i;
                    }
                    if(is_root&&key==L"width")w=dimension(str);
                    if(is_root&&key==L"height")h=dimension(str);
                    result.xml+=" "+ascii(key)+"=\""+str+"\"";
                }
                attr=reader->MoveToNextAttribute();
            }
            check(attr,"Read SVG attributes");
            check(reader->MoveToElement(),"Return to SVG element");
            if(is_root){
                if(w<=0||h<=0)throw std::runtime_error("Explicit SVG width and height required");
                result.width=static_cast<unsigned>(std::ceil(w));result.height=static_cast<unsigned>(std::ceil(h));
            }
            if(empty){
                result.xml+="/>";
                if(is_root)closed=true;
            }else{result.xml+=">";stack.push_back(name);}
        }else if(kind==XmlNodeType_EndElement){
            const auto name=field(&IXmlReader::GetLocalName);
            if(stack.empty()||stack.back()!=name)throw std::runtime_error("SVG element mismatch");
            result.xml+="</"+ascii(name)+">";stack.pop_back();
            if(stack.empty())closed=true;
        }else throw std::runtime_error("Unsupported SVG XML node");
    }
    check(status,"Malformed SVG XML");
    if(!root||!closed||!stack.empty()||!result.width||!result.height)
        throw std::runtime_error("Incomplete SVG document");
    for(const auto& ref:references)if(!paint_ids.contains(ref))
        throw std::runtime_error("Missing SVG local resource");
    return result;
}

inline media::DecodedDimensions render(std::span<const std::byte> input,std::span<std::byte> output){
    const auto document=sanitize(input);
    const auto w=document.width,h=document.height;
    const auto pixels=static_cast<std::uint64_t>(w)*h;
    if(pixels>8ull*1024*1024||pixels*3>output.size())
        throw std::runtime_error("SVG raster budget exceeded");
    ComPtr<ID3D11Device> d3d;ComPtr<ID3D11DeviceContext> immediate;
    D3D_FEATURE_LEVEL level{};
    check(D3D11CreateDevice(nullptr,D3D_DRIVER_TYPE_WARP,nullptr,D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        nullptr,0,D3D11_SDK_VERSION,d3d.GetAddressOf(),&level,immediate.GetAddressOf()),"Create SVG software device");
    ComPtr<IDXGIDevice> dxgi;check(d3d.As(&dxgi),"Create SVG DXGI device");
    ComPtr<ID2D1Factory1> factory;
    check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,__uuidof(ID2D1Factory1),nullptr,
        reinterpret_cast<void**>(factory.GetAddressOf())),"Create SVG renderer factory");
    ComPtr<ID2D1Device> device;check(factory->CreateDevice(dxgi.Get(),device.GetAddressOf()),"Create SVG render device");
    ComPtr<ID2D1DeviceContext> base;
    check(device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,base.GetAddressOf()),"Create SVG context");
    ComPtr<ID2D1DeviceContext5> context;check(base.As(&context),"SVG rendering not supported");
    const D2D1_SIZE_U size{w,h};
    const D2D1_PIXEL_FORMAT format{DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED};
    const D2D1_BITMAP_PROPERTIES1 target_properties{format,96.f,96.f,D2D1_BITMAP_OPTIONS_TARGET,nullptr};
    ComPtr<ID2D1Bitmap1> target;
    check(context->CreateBitmap(size,nullptr,0,&target_properties,target.GetAddressOf()),"Allocate SVG render target");
    context->SetTarget(target.Get());
    ComPtr<IStream> xml;
    xml.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(document.xml.data()),static_cast<UINT>(document.xml.size())));
    if(!xml)throw std::runtime_error("Cannot create sanitized SVG stream");
    ComPtr<ID2D1SvgDocument> svg;
    check(context->CreateSvgDocument(xml.Get(),D2D1_SIZE_F{static_cast<float>(w),static_cast<float>(h)},svg.GetAddressOf()),"Parse sanitized SVG");
    context->BeginDraw();
    const D2D1_COLOR_F white{1.f,1.f,1.f,1.f};context->Clear(&white);
    context->DrawSvgDocument(svg.Get());
    check(context->EndDraw(),"Rasterize sanitized SVG");
    context->SetTarget(nullptr);
    const D2D1_BITMAP_PROPERTIES1 read_properties{format,96.f,96.f,
        static_cast<D2D1_BITMAP_OPTIONS>(D2D1_BITMAP_OPTIONS_CPU_READ|D2D1_BITMAP_OPTIONS_CANNOT_DRAW),nullptr};
    ComPtr<ID2D1Bitmap1> readable;
    check(context->CreateBitmap(size,nullptr,0,&read_properties,readable.GetAddressOf()),"Allocate SVG readback");
    check(readable->CopyFromBitmap(nullptr,target.Get(),nullptr),"Copy SVG raster");
    D2D1_MAPPED_RECT mapped{};
    check(readable->Map(D2D1_MAP_OPTIONS_READ,&mapped),"Map SVG raster");
    struct Unmap {ID2D1Bitmap1* bitmap;~Unmap(){bitmap->Unmap();}} guard{readable.Get()};
    if(!mapped.bits||mapped.pitch<static_cast<std::uint64_t>(w)*4)
        throw std::runtime_error("Invalid SVG raster pitch");
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x){
        const auto* p=mapped.bits+static_cast<std::size_t>(y)*mapped.pitch+static_cast<std::size_t>(x)*4;
        const auto at=(static_cast<std::size_t>(y)*w+x)*3;
        if(p[3]!=255)throw std::runtime_error("SVG white composite incomplete");
        output[at]=static_cast<std::byte>(p[2]);output[at+1]=static_cast<std::byte>(p[1]);output[at+2]=static_cast<std::byte>(p[0]);
    }
    return {w,h,static_cast<std::size_t>(pixels*3)};
}
} // namespace media_worker::svg
