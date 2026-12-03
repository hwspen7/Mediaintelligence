#include "image_processing/bmp_decode.hpp"
#include "image_processing/raw_signature.hpp"
#include "image_processing/image_precision.hpp"
#include "system_security/private_workspace.hpp"
#include <chrono>
#include <array>
#include <fstream>
#include <thread>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <algorithm>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
template<class F>void rejects(F f){bool rejected=false;try{f();}catch(const std::exception&){rejected=true;}require(rejected,"Invalid BMP accepted");}
void put(std::vector<std::byte>& b,std::size_t i,unsigned v,unsigned n){
    for(unsigned j=0;j<n;++j)b[i+j]=static_cast<std::byte>((v>>(8*j))&255u);
}
std::vector<std::byte> fixture(){
    std::vector<std::byte> b(70);
    put(b,0,0x4d42,2);put(b,2,70,4);put(b,10,54,4);put(b,14,40,4);
    put(b,18,2,4);put(b,22,2,4);put(b,26,1,2);put(b,28,24,2);put(b,34,16,4);
    // Bottom row: blue, white. Top row: red, green.
    put(b,54,255,1);put(b,57,0xffffff,3);put(b,64,255,1);put(b,66,255,1);
    return b;
}
// Independent, uncompressed 16-bit CFA DNG fixture. No embedded preview.
// All metadata and sensor samples are written directly, not by LibRaw.
std::vector<std::byte> dng_fixture(unsigned sample,unsigned width=128,unsigned height=96){
    struct Tag{unsigned id,type,count,value;};
    constexpr unsigned tag_count=25;
    constexpr unsigned first_data=8+2+12*tag_count+4;
    constexpr unsigned make=first_data,model=make+20,matrix=model+20,neutral=matrix+72,pixels=neutral+24;
    const std::array<Tag,tag_count> tags{{
        {254,4,1,0},{256,4,1,width},{257,4,1,height},{258,3,1,16},{259,3,1,1},
        {262,3,1,32803},{271,2,18,make},{272,2,15,model},{273,4,1,pixels},
        {277,3,1,1},{278,4,1,height},{279,4,1,width*height*2},{284,3,1,1},
        {33421,3,2,0x00020002},{33422,1,4,0x02010100},
        {50706,1,4,0x00000401},{50707,1,4,0x00000101},
        {50708,2,15,model},{50710,1,3,0x00020100},{50711,3,1,1},{50714,3,1,0},{50717,4,1,4095},
        {50721,10,9,matrix},{50728,5,3,neutral},{50778,3,1,21}
    }};
    std::vector<std::byte> result(pixels+width*height*2);
    put(result,0,0x4949,2);put(result,2,42,2);put(result,4,8,4);put(result,8,tag_count,2);
    for(std::size_t i=0;i<tags.size();++i){
        const auto offset=10+12*i;const auto& tag=tags[i];
        put(result,offset,tag.id,2);put(result,offset+2,tag.type,2);
        put(result,offset+4,tag.count,4);put(result,offset+8,tag.value,4);
    }
    const auto copy=[&](std::size_t offset,std::string_view text){
        for(std::size_t i=0;i<text.size();++i)result[offset+i]=static_cast<std::byte>(text[i]);
    };
    copy(make,"MediaIntelligence");copy(model,"Reference DNG1");
    for(unsigned i=0;i<9;++i){put(result,matrix+8*i,i%4==0?1u:0u,4);put(result,matrix+8*i+4,1,4);}
    for(unsigned i=0;i<3;++i){put(result,neutral+8*i,1,4);put(result,neutral+8*i+4,1,4);}
    for(unsigned i=0;i<width*height;++i)put(result,pixels+2*i,sample,2);
    return result;
}
#ifdef _WIN32
std::vector<std::byte> from_hex(std::string_view value){
    const auto digit=[](char c)->unsigned{
        if(c>='0'&&c<='9')return static_cast<unsigned>(c-'0');
        if(c>='a'&&c<='f')return static_cast<unsigned>(c-'a'+10);
        throw std::invalid_argument("Invalid test fixture hex");
    };
    require(value.size()%2==0,"Invalid fixture length");
    std::vector<std::byte> result;
    for(std::size_t i=0;i<value.size();i+=2)result.push_back(static_cast<std::byte>(digit(value[i])*16+digit(value[i+1])));
    return result;
}
struct Workspace{
    std::filesystem::path path;
    Workspace(){
        const auto seed=std::chrono::steady_clock::now().time_since_epoch().count();
        path=media::create_private_workspace(std::filesystem::temp_directory_path()/("media-bmp-"+std::to_string(seed)));
    }
    ~Workspace(){std::error_code ec;std::filesystem::remove_all(path,ec);}
};
#endif
}
#ifdef _WIN32
int wmain(int argc,wchar_t** argv){
#else
int main(){
#endif
    try{
        {
            media::LightAccumulator light;
            for(const auto v:{-1.,0.,.125,2.})light.append(v);
            const auto hdr=light.finish(media::LightBasis::exr_y);
            require(hdr.nonpositive==2&&hdr.above_one==1&&hdr.minimum_positive==.125&&hdr.range_stops==4.,"Relative luminance range oracle");
            const auto weights=media::luminance_weights({.64,.33,.30,.60,.15,.06,.3127,.3290});
            for(unsigned c=0;c<3;++c)require(std::abs(weights[c]-media::rec709_luminance[c])<1e-12,"Rec709 matrix oracle");
            media::SampleAccumulator samples;
            samples.append(65534);samples.append(65535);
            const auto statistics=samples.finish();
            require(statistics.count==2&&statistics.minimum==65534&&statistics.maximum==65535&&
                statistics.mean==65534.5&&statistics.variance==.25,"Exact 16-bit adjacent code oracle");
            media::SampleAccumulator floating;floating.append(-.25);floating.append(4.25);
            const auto wide=floating.finish();
            require(wide.mean==2.&&wide.variance==5.0625,"Signed and over-range floating pixel oracle");
            media::PrecisionImage image{2,1,1,32,0,1,media::PixelDomain::floating_code,0,0,0,{}};
            image.channel[0]=wide;
            std::array<std::byte,media::precision_response_bytes> encoded{};
            require(media::write_precision(encoded,image)==encoded.size(),"Precision wire extent");
            const auto decoded=media::parse_precision(encoded);
            require(decoded.channel[0].mean==2.&&decoded.channel[0].variance==5.0625,"Binary64 pixel evidence");
            media::precision_put64(encoded,48,0x7ff8000000000000ull);
            rejects([&]{static_cast<void>(media::parse_precision(encoded));});
        }
        const auto b=fixture();
        const auto dng_dark=dng_fixture(512),dng_bright=dng_fixture(3072);
        require(media::is_raw_candidate(dng_dark)&&!media::is_raw_candidate(b),"RAW signature dispatch");
        // An ordinary reduced preview IFD followed by a CFA SubIFD.
        std::vector<std::byte> nested(44);
        put(nested,0,0x4949,2);put(nested,2,42,2);put(nested,4,8,4);put(nested,8,1,2);
        put(nested,10,330,2);put(nested,12,4,2);put(nested,14,1,4);put(nested,18,26,4);
        put(nested,26,1,2);put(nested,28,262,2);put(nested,30,3,2);put(nested,32,1,4);put(nested,36,32803,2);
        require(media::is_raw_candidate(nested),"RAW SubIFD before preview");
        rejects([&]{static_cast<void>(media::is_raw_candidate(std::span(nested).first(39)));});
        auto cycle=nested;put(cycle,18,8,4);require(!media::is_raw_candidate(cycle),"TIFF cyclic directory termination");
        std::vector<std::byte> pixels(12);
        const auto dims=media::decode_bmp_rgb(b,pixels);
        const std::vector<std::byte> expected{std::byte{255},std::byte{0},std::byte{0},
            std::byte{0},std::byte{255},std::byte{0},std::byte{0},std::byte{0},std::byte{255},
            std::byte{255},std::byte{255},std::byte{255}};
        require(dims.width==2&&dims.height==2&&dims.bytes==12&&pixels==expected,"Decoded pixel mismatch");
        for(std::size_t i=0;i<b.size();++i)
            rejects([&]{static_cast<void>(media::decode_bmp_rgb(std::span(b).first(i),pixels));});
        auto invalid=b;put(invalid,18,0x7fffffff,4);
        rejects([&]{static_cast<void>(media::decode_bmp_rgb(invalid,pixels));});
        rejects([&]{static_cast<void>(media::decode_bmp_rgb(b,std::span(pixels).first(11)));});
#ifdef _WIN32
        require(argc==3,"Missing worker paths");
        Workspace workspace;
        const auto exe=std::filesystem::path(argv[1]);
        const auto fp=media::fingerprint(exe);
        const media::ArtifactExpectation artifact{fp.identity.size,fp.sha256};
        require(SetEnvironmentVariableW(L"MEDIAINTELLIGENCE_TEST_SECRET",L"fixture-only")!=FALSE,"Set environment fixture");
        const auto image=media::decode_bmp_in_worker(exe,artifact,workspace.path,b,12);
        require(SetEnvironmentVariableW(L"MEDIAINTELLIGENCE_TEST_SECRET",nullptr)!=FALSE,"Clear environment fixture");
        require(image.rgb==expected&&image.dimensions.width==2,"IPC pixel mismatch");
        rejects([&]{static_cast<void>(media::decode_bmp_in_worker(exe,artifact,workspace.path,invalid,12));});
        rejects([&]{static_cast<void>(media::decode_bmp_in_worker(exe,artifact,workspace.path,b,11));});
        const auto png=from_hex("89504e470d0a1a0a0000000d4948445200000010000000100802000000909168360000001949444154789c63d4a838c1400a602249f5a886510d434a03007f5c0188117a00f40000000049454e44ae426082");
        const auto jpeg=from_hex("ffd8ffe000104a46494600010100000100010000ffdb00430002010101010102010101020202020204030202020205040403"
            "04060506060605060606070908060709070606080b08090a0a0a0a0a06080b0c0b0a0c090a0a0affdb004301020202020202"
            "050303050a0706070a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a0a"
            "0a0a0a0a0a0a0a0a0a0a0a0affc00011080010001003012200021101031101ffc4001f000001050101010101010000000000"
            "0000000102030405060708090a0bffc400b5100002010303020403050504040000017d010203000411051221314106135161"
            "07227114328191a1082342b1c11552d1f02433627282090a161718191a25262728292a3435363738393a434445464748494a"
            "535455565758595a636465666768696a737475767778797a838485868788898a92939495969798999aa2a3a4a5a6a7a8a9aa"
            "b2b3b4b5b6b7b8b9bac2c3c4c5c6c7c8c9cad2d3d4d5d6d7d8d9dae1e2e3e4e5e6e7e8e9eaf1f2f3f4f5f6f7f8f9faffc400"
            "1f0100030101010101010101010000000000000102030405060708090a0bffc400b511000201020404030407050404000102"
            "77000102031104052131061241510761711322328108144291a1b1c109233352f0156272d10a162434e125f11718191a2627"
            "28292a35363738393a434445464748494a535455565758595a636465666768696a737475767778797a82838485868788898a"
            "92939495969798999aa2a3a4a5a6a7a8a9aab2b3b4b5b6b7b8b9bac2c3c4c5c6c7c8c9cad2d3d4d5d6d7d8d9dae2e3e4e5e6"
            "e7e8e9eaf2f3f4f5f6f7f8f9faffda000c03010002110311003f00f23a28a2bfb50fe433ffd9");
        for(const auto* encoded:{&png,&jpeg}){
            const auto decoded=media::decode_bmp_in_worker(exe,artifact,workspace.path,*encoded,768);
            require(decoded.dimensions.width==16&&decoded.dimensions.height==16&&decoded.rgb.size()==768,
                "PNG/JPEG geometry mismatch");
            const std::array<int,3> color{40,120,200};
            for(std::size_t i=0;i<decoded.rgb.size();++i){
                const auto value=static_cast<int>(std::to_integer<unsigned>(decoded.rgb[i]));
                const auto expected_color=color[i%3];
                require(value>=expected_color-3&&value<=expected_color+3,"PNG/JPEG pixel mismatch");
            }
            rejects([&]{static_cast<void>(media::decode_bmp_in_worker(exe,artifact,workspace.path,*encoded,767));});
        }
        rejects([&]{static_cast<void>(media::decode_bmp_in_worker(exe,artifact,workspace.path,std::span(png).first(8),768));});
        const std::array unsupported{std::byte{0x52},std::byte{0x49},std::byte{0x46},std::byte{0x46}};
        bool image_diagnostic=false;
        try{static_cast<void>(media::decode_bmp_in_worker(exe,artifact,workspace.path,unsupported,768));}
        catch(const std::runtime_error& e){
            const std::string_view message(e.what());
#ifdef MEDIA_EXTENDED_CODECS
            image_diagnostic=message.find("Open bounded media stream")!=std::string_view::npos;
#else
            image_diagnostic=message.find("Unsupported image format")!=std::string_view::npos;
#endif
        }
        require(image_diagnostic,"Image worker must return authenticated decoder diagnostic");
        const auto gif=from_hex("474946383761040004008100002878c80000000000000000002c00000000040004000008090001081c48b0208080003b");
        const auto tiff=from_hex("49492a00080000000a0000010400010000000400000001010400010000000400000002010300030000008600000003010300010000000100000006010300010000000200000011010400010000008c0000001501030001000000030000001601040001000000040000001701040001000000300000001c0103000100000001000000000000000800080008002878c82878c82878c82878c82878c82878c82878c82878c82878c82878c82878c82878c82878c82878c82878c82878c82878c8");
        const auto indexed_bmp=from_hex("424d4a000000000000003a000000280000000400000004000000010008000000000010000000c40e0000c40e00000100000001000000c878280000000000000000000000000000000000");
        for(const auto* encoded:{&gif,&tiff,&indexed_bmp}){
            const auto decoded=media::decode_bmp_in_worker(exe,artifact,workspace.path,*encoded,48);
            require(decoded.dimensions.width==4&&decoded.dimensions.height==4&&decoded.rgb.size()==48,"Extended image geometry");
            const std::array<unsigned,3> expected_rgb{40,120,200};
            for(std::size_t k=0;k<decoded.rgb.size();++k)
                require(std::to_integer<unsigned>(decoded.rgb[k])==expected_rgb[k%3],"Extended image pixel oracle");
            rejects([&]{static_cast<void>(media::decode_bmp_in_worker(exe,artifact,workspace.path,*encoded,47));});
        }
        const auto oriented_tiff=from_hex("49492a00080000000b000001040001000000030000000101040001000000020000000201030003000000920000000301030001000000010000000601030001000000020000001101040001000000980000001201030001000000060000001501030001000000030000001601040001000000020000001701040001000000120000001c010300010000000100000000000000080008000800ff000000ff000000ff000000ffffffffff00");
        const auto rotated=media::decode_bmp_in_worker(exe,artifact,workspace.path,oriented_tiff,18);
        require(rotated.dimensions.width==2&&rotated.dimensions.height==3,"EXIF rotate 90 geometry");
        const std::array<unsigned,18> rotation_oracle{0,0,0,255,0,0,255,255,255,0,255,0,255,255,0,0,0,255};
        for(std::size_t k=0;k<rotation_oracle.size();++k)require(std::to_integer<unsigned>(rotated.rgb[k])==rotation_oracle[k],"EXIF rotate 90 pixel oracle");
        // Independent TIFF grayscale fixtures, retaining native sample codes.
        const auto precise_tiff=[](bool floating){
            constexpr unsigned tags=11,pixel_offset=8+2+tags*12+4;
            std::vector<std::byte> bytes(pixel_offset+(floating?16:8));
            put(bytes,0,0x4949,2);put(bytes,2,42,2);put(bytes,4,8,4);put(bytes,8,tags,2);
            const std::array<std::array<unsigned,4>,tags> fields{{
                {256,4,1,2},{257,4,1,2},{258,3,1,floating?32u:16u},{259,3,1,1},{262,3,1,1},
                {273,4,1,pixel_offset},{277,3,1,1},{278,4,1,2},{279,4,1,floating?16u:8u},
                {284,3,1,1},{339,3,1,floating?3u:1u}}};
            for(std::size_t j=0;j<fields.size();++j){
                const auto at=10+12*j;const auto& field=fields[j];
                put(bytes,at,field[0],2);put(bytes,at+2,field[1],2);put(bytes,at+4,field[2],4);put(bytes,at+8,field[3],4);
            }
            for(unsigned p=0;p<4;++p)
                if(floating)put(bytes,pixel_offset+4*p,std::bit_cast<std::uint32_t>(p%2?4.25f:-.25f),4);
                else put(bytes,pixel_offset+2*p,65534+p%2,2);
            return bytes;
        };
        const auto write_fixture=[&](const std::filesystem::path& path,const std::vector<std::byte>& bytes){
            std::ofstream out(path,std::ios::binary);
            out.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
            out.close();require(static_cast<bool>(out),"Write precision fixture");
        };
        for(const bool floating:{false,true}){
            const auto path=workspace.path/(floating?"precise32.tiff":"precise16.tiff");
            write_fixture(path,precise_tiff(floating));
            const auto before=media::fingerprint(path);
            const auto evidence=media::observe_image_precision(exe,artifact,workspace.path,path);
            require(evidence.width==2&&evidence.height==2&&evidence.channels==1&&evidence.bits==(floating?32u:16u)&&
                evidence.domain==(floating?media::PixelDomain::floating_code:media::PixelDomain::unsigned_code),"Native TIFF precision geometry/domain");
            const auto& c=evidence.channel[0];
            require(c.count==4&&c.minimum==(floating?-.25:65534.)&&c.maximum==(floating?4.25:65535.)&&
                std::abs(c.mean-(floating?2.:65534.5))<1e-12&&std::abs(c.variance-(floating?5.0625:.25))<1e-12,"Native TIFF exact code oracle");
            require(media::fingerprint(path).sha256==before.sha256,"Precision source unchanged");
            rejects([&]{static_cast<void>(media::observe_image_precision(exe,artifact,workspace.path,path,1));});
        }
#ifdef MEDIA_EXTENDED_CODECS
        // Byte-level EXR fixtures, constructed independently of OpenEXR.
        const std::array<std::vector<std::byte>,2> hdr_samples{from_hex("762f3101020000006368616e6e656c730063686c697374003700000042000200000000000000010000000100000047000200000000000000010000000100000052000200000000000000010000000100000000636f6d7072657373696f6e00636f6d7072657373696f6e0001000000006461746157696e646f7700626f7832690010000000feffffffffffffff0000000000000000646973706c617957696e646f7700626f7832690010000000feffffffffffffff00000000000000006c696e654f72646572006c696e654f72646572000100000000706978656c417370656374526174696f00666c6f617400040000000000803f73637265656e57696e646f7743656e746572007632660008000000000000000000000073637265656e57696e646f77576964746800666c6f617400040000000000803f0049010000000000007501000000000000ffffffff24000000000080400000804000008040000080be000080be000080be0000003e0000003e0000003e0000000024000000000080400000804000008040000080be000080be000080be0000003e0000003e0000003e"),from_hex("762f3101020200006368616e6e656c730063686c697374003700000042000200000000000000010000000100000047000200000000000000010000000100000052000200000000000000010000000100000000636f6d7072657373696f6e00636f6d7072657373696f6e0001000000006461746157696e646f7700626f7832690010000000feffffffffffffff0000000000000000646973706c617957696e646f7700626f7832690010000000feffffffffffffff00000000000000006c696e654f72646572006c696e654f72646572000100000000706978656c417370656374526174696f00666c6f617400040000000000803f73637265656e57696e646f7743656e746572007632660008000000000000000000000073637265656e57696e646f77576964746800666c6f617400040000000000803f74696c65730074696c65646573630009000000020000000200000000006501000000000000a90100000000000000000000000000000000000000000000300000000000804000008040000080be000080be0000003e0000003e0000804000008040000080be000080be0000003e0000003e010000000000000000000000000000001800000000008040000080be0000003e00008040000080be0000003e")};
        for(std::size_t i=0;i<hdr_samples.size();++i){
            const auto path=workspace.path/(i?"tiled.exr":"scanline.exr");
            write_fixture(path,hdr_samples[i]);
            const auto original=media::fingerprint(path);
            const auto result=media::observe_image_precision(exe,artifact,workspace.path,path);
            require(result.domain==media::PixelDomain::exr_float_code&&result.width==3&&result.height==2&&result.channels==3,"EXR exact geometry");
            const std::array<double,3> oracle{.125,-.25,4.};
            for(unsigned c=0;c<3;++c)require(result.channel[c].count==6&&result.channel[c].minimum==oracle[c]&&
                result.channel[c].maximum==oracle[c]&&result.channel[c].variance==0,"EXR signed and super-white pixel oracle");
            const auto expected_light=media::rec709_luminance[0]*.125-media::rec709_luminance[1]*.25+media::rec709_luminance[2]*4.;
            require(result.light.basis==media::LightBasis::exr_default_rec709&&result.light.luminance.count==6&&
                std::abs(result.light.luminance.mean-expected_light)<1e-12&&result.light.range_stops==0.,"EXR relative luminance oracle");
            require(media::fingerprint(path).sha256==original.sha256,"EXR source unchanged");
        }
        const auto icc_path=workspace.path/"profile.png";
        write_fixture(icc_path,from_hex("89504e470d0a1a0a0000000d4948445200000002000000020802000000fdd49a7300000175694343504943432050726f66696c650000789c75913d4bc35014861f5ba5a215451d441c3aa83858100571d43ab81491aae0d792a4492ba46d4852a4b80a2e0e0507d1c5afc17fa0abe0aa20088a20e2ece8d72212cfb54245f4869bf3f0defb1e4ede4028691b39af76147279df4d4d246273f30bb1c82351c2b4d24254333c676c6a2ac9bfebed9a1a55afe2aad7fff7fe5c8d69d333a0a65e78d8705c5f58a621b9e23b8a3784db8dac9616de13ee776540e173a5eb157e509ca9f08b627726350e21d53396f9c1fa0f36b26e4eb84fb83b67178def79d49744cdfcecb4d44ed95d78a49820410c9d22cbd8f8c4a5e625b3bf7d035fbe490ae231e4ed50c2154786ac78fb452d4a5753aa25ba298f4d49e5fe3b4fcf1a1aac748f26a0ee3e089e7b20b2091fe52078df0f828f0308dfc169beea2f484e23afa297ab5af72e34afc1f15955d3b7e0641d3a6e1dcdd5bea4b0ec9065c1d31134cd43db25342c56b2fa3ee7f0066656e5175dc0f60ef4cafde6a54fbe6a67ebb1dcfc010000001649444154789c636c70f8cfc0c0c0c4c0c0c0c0c00000149f01c3cdac481a0000000049454e44ae426082"));
        const auto color=media::observe_image_precision(exe,artifact,workspace.path,icc_path,0,
            {256*1024*1024,30000,media::WorkerIsolation::app_container},{},true);
        const auto eotf=[](double x){return x<=.04045?x/12.92:std::pow((x+.055)/1.055,2.4);};
        require(color.domain==media::PixelDomain::linear_srgb&&color.channels==3&&color.width==2&&color.height==2,"ICC linear domain");
        const std::array<double,3> linear_oracle{eotf(128./255.),eotf(64./255.),1.};
        for(unsigned c=0;c<3;++c)require(std::abs(color.channel[c].mean-linear_oracle[c])<.001,"Independent sRGB transfer oracle");
        require(color.light.basis==media::LightBasis::icc_linear_srgb&&color.light.luminance.count==4,"ICC luminance evidence");
        // Independent encoded fixtures: HEVC from x265, AV1 from AOM/Pillow,
        // and lossless JPEG XL from FFmpeg. Known source codes are not
        // generated by the decoder under test.
        struct ModernFixture{const char* name;const char* hex;unsigned width,height,bits,channels;std::array<double,4> oracle;double tolerance;};
        const std::array<ModernFixture,6> modern{{
            {"gray.heic",
                "0000001c6674797068656963000000006d696631686569636d696166000001626d657461000000000000002f68646c720000000000000000706963740000000000000000000000005069637475726548616e646c6572000000000e7069746d0000000000010000001e696c6f63000000004400000100010000000100000186000000210000002869696e660000000000010000001a696e6665020000000001000068766331436f6c6f7200000000d369707270000000b46970636f0000001469737065000000000000004000000040000000107069786900000000030808080000007568766343010160000000900000000000fff000fcfdf8f800000f03a00001001840010c01ffff0160000003009000000300000300ff959809a1000100294201010160000003009000000300000300ffa020810596566924caf016808000000300800000030084a2000100064401c171a91200000013636f6c726e636c78000200020002000000001769706d61000000000000000100010401028304000000296d6461740000001d2801af05b8100c7f80d6ff2a1eab39a65a8e46b501aeaaad9154685bb8",64,64,8,3,{129.,129.,129.,0.},3.},
            {"gray10.avif",
                "00000020667479706176696600000000617669666d6966316d6961664d413142000000f96d657461000000000000002f68646c720000000000000000706963740000000000000000000000005069637475726548616e646c6572000000000e7069746d0000000000010000001e696c6f630000000044000001000100000001000001210000001a0000002869696e660000000000010000001a696e6665020000000001000061763031436f6c6f72000000006a697072700000004b6970636f0000001469737065000000000000004000000040000000107069786900000000030a0a0a0000000c6176314381004c0000000013636f6c726e636c78000200020002000000001769706d61000000000000000100010401028304000000226d6461740a0a00000002afff9b5f3808320c10008000004b180de4bfffa0",64,64,10,3,{512.,512.,512.,0.},12.},
            {"gray12.avif",
                "0000001c667479706176696600000000617669666d6966316d696166000000f96d657461000000000000002f68646c720000000000000000706963740000000000000000000000005069637475726548616e646c6572000000000e7069746d0000000000010000001e696c6f6300000000440000010001000000010000011d0000001a0000002869696e660000000000010000001a696e6665020000000001000061763031436f6c6f72000000006a697072700000004b6970636f0000001469737065000000000000004000000040000000107069786900000000030c0c0c0000000c6176314381406c0000000013636f6c726e636c78000200020002000000001769706d61000000000000000100010401028304000000226d6461740a0a40000002afff9b5f3c61320c10008000004b17dd214bfffa",64,64,12,3,{2048.,2048.,2048.,0.},48.},
            {"alpha.avif",
                "00000020667479706176696600000000617669666d6966316d6961664d413141000001866d657461000000000000002168646c72000000000000000070696374000000000000000000000000000000000e7069746d0000000000010000002c696c6f630000000044000002000100000001000001bc00000022000200000001000001ae0000000e0000004269696e660000000000020000001a696e6665020000000001000061763031436f6c6f72000000001a696e6665020000000002000061763031416c706861000000001a69726566000000000000000e6175786c000200010001000000c3697072700000009d6970636f0000001469737065000000000000001000000010000000107069786900000000030808080000000c617631438120000000000013636f6c726e636c780001000d0006800000000e706978690000000001080000000c6176314381001c0000000038617578430000000075726e3a6d7065673a6d706567423a636963703a73797374656d733a617578696c696172793a616c706861000000001e69706d6100000000000000020001040102830400020401058607000000386d64617412000a05180cffd854320310001312000a08380cffd8404341a432141000003950bb249e09dbaac1a9405d1c34d952d0",16,16,8,4,{39.,121.,199.,128.},3.},
            {"high.jxl",
                "0000000c4a584c200d0a870a00000014667479706a786c20000000006a786c20000000096a786c6c0a000000356a786c63ff0a1810fc087e80040810100078004b12c5828524da801cb2e7c63800f3030000d7ef010001f8008002000000",4,4,16,4,{65534.,65535.,257.,32768.},0.},
            {"float.jxl",
                "0000000c4a584c200d0a870a00000014667479706a786c20000000006a786c20000000096a786c6c0a000000446a786c63ff0a18107200458b08040100b8004b12c58285241a8fb8b185920f0a967ca7000000bc00009003005501500000000f000032005015000f0000000000",4,4,32,3,{.125,.5,2.,0.},0.}
        }};
        for(const auto& sample_spec:modern){
            const auto bytes=from_hex(sample_spec.hex);
            const auto path=workspace.path/sample_spec.name;
            write_fixture(path,bytes);
            const auto before=media::fingerprint(path);
            const auto evidence=media::observe_image_precision(exe,artifact,workspace.path,path);
            require(evidence.width==sample_spec.width&&evidence.height==sample_spec.height&&evidence.bits==sample_spec.bits&&
                evidence.channels==sample_spec.channels&&evidence.frames==1&&evidence.frame==0&&
                evidence.domain==(sample_spec.bits==32?media::PixelDomain::decoded_color_float:media::PixelDomain::decoded_color_code),"Modern format native geometry and domain");
            for(unsigned c=0;c<sample_spec.channels;++c){
                const auto& s=evidence.channel[c];
                require(s.count==static_cast<std::uint64_t>(sample_spec.width)*sample_spec.height&&
                    std::abs(s.minimum-sample_spec.oracle[c])<=sample_spec.tolerance&&std::abs(s.maximum-sample_spec.oracle[c])<=sample_spec.tolerance,
                    "Modern format independent channel oracle");
            }
            const auto rendered=media::decode_bmp_in_worker(exe,artifact,workspace.path,bytes,
                static_cast<std::size_t>(sample_spec.width)*sample_spec.height*3,
                {256*1024*1024,30000,media::WorkerIsolation::app_container});
            require(rendered.dimensions.width==sample_spec.width&&rendered.dimensions.height==sample_spec.height,"Modern RGB8 geometry");
            const auto max=sample_spec.bits==32?1.:std::ldexp(1.,static_cast<int>(sample_spec.bits))-1.;
            for(std::size_t p=0;p<rendered.rgb.size();++p){
                const auto expected_code=std::lround(std::clamp(sample_spec.oracle[p%3]/max,0.,1.)*255.);
                require(std::abs(static_cast<long>(std::to_integer<unsigned>(rendered.rgb[p]))-expected_code)<=4,"Modern RGB8 pixel oracle");
            }
            require(media::fingerprint(path).sha256==before.sha256,"Modern source unchanged");
            rejects([&]{static_cast<void>(media::observe_image_precision(exe,artifact,workspace.path,path,1));});
            const auto truncated=workspace.path/"modern-truncated.bin";
            write_fixture(truncated,std::vector<std::byte>(bytes.begin(),bytes.begin()+static_cast<std::ptrdiff_t>(bytes.size()/2)));
            rejects([&]{static_cast<void>(media::observe_image_precision(exe,artifact,workspace.path,truncated));});
        }
        // A bare JPEG XL codestream must be recognized without a filename or container.
        const auto container=from_hex(modern[4].hex);
        const auto bare=std::span(container).subspan(49);
        const auto bare_path=workspace.path/"bare.bin";
        write_fixture(bare_path,std::vector<std::byte>(bare.begin(),bare.end()));
        const auto bare_evidence=media::observe_image_precision(exe,artifact,workspace.path,bare_path);
        require(bare_evidence.bits==16&&bare_evidence.channel[0].minimum==65534.,"Bare JPEG XL codestream");
        // Two independently encoded AV1 items. The second item is primary;
        // item selection must follow the primary-first rule, not file order.
        const auto collection=from_hex("00000020667479706176696600000000617669666d6966316d6961664d413142000001286d657461000000000000002f68646c720000000000000000706963740000000000000000000000005069637475726548616e646c6572000000000e7069746d0000000000020000002c696c6f6300000000440000020001000000010000015000000018000200000001000001680000001b0000004269696e660000000000020000001a696e6665020000000001000061763031436f6c6f72000000001a696e6665020000000002000061763031436f6c6f720000000071697072700000004b6970636f0000001469737065000000000000004000000040000000107069786900000000030808080000000c6176314381000c0000000013636f6c726e636c78000200020002000000001e69706d61000000000000000200010401028304000204010283040000003b6d6461740a0a00000002afff9b5f3008320a10008000004a7df7ffff0a0a00000002afff9b5f3008320d10008000004b0fc7a34fbfffa0");
        const auto collection_path=workspace.path/"collection.avif";
        write_fixture(collection_path,collection);
        const auto primary=media::observe_image_precision(exe,artifact,workspace.path,collection_path,0);
        const auto secondary=media::observe_image_precision(exe,artifact,workspace.path,collection_path,1);
        require(primary.frames==2&&secondary.frames==2&&primary.frame==0&&secondary.frame==1&&
            primary.channel[0].minimum>=252.&&std::abs(secondary.channel[0].mean-129.)<=3.,"HEIF primary-first item selection");
        rejects([&]{static_cast<void>(media::observe_image_precision(exe,artifact,workspace.path,collection_path,2));});
        rejects([&]{static_cast<void>(media::decode_bmp_in_worker(exe,artifact,workspace.path,collection,64*64*3,
            {256*1024*1024,30000,media::WorkerIsolation::app_container}));});
        // Tiled 32-bit integer TIFF with partial tiles at right/bottom.
        // Padding values deliberately differ; they must not enter evidence.
        const auto tiled=[](bool signed_samples){
            constexpr unsigned w=19,h=17,tw=16,th=16,tiles=4,tags=12;
            constexpr unsigned offsets=8+2+tags*12+4,counts=offsets+tiles*4,pixels=counts+tiles*4,tile_bytes=tw*th*4;
            std::vector<std::byte> bytes(pixels+tiles*tile_bytes);
            put(bytes,0,0x4949,2);put(bytes,2,42,2);put(bytes,4,8,4);put(bytes,8,tags,2);
            const std::array<std::array<unsigned,4>,tags> fields{{
                {256,4,1,w},{257,4,1,h},{258,3,1,32},{259,3,1,1},{262,3,1,1},{277,3,1,1},
                {284,3,1,1},{322,4,1,tw},{323,4,1,th},{324,4,tiles,offsets},{325,4,tiles,counts},{339,3,1,signed_samples?2u:1u}}};
            for(std::size_t j=0;j<fields.size();++j){
                const auto at=10+12*j;const auto& field=fields[j];
                put(bytes,at,field[0],2);put(bytes,at+2,field[1],2);put(bytes,at+4,field[2],4);put(bytes,at+8,field[3],4);
            }
            for(unsigned tile=0;tile<tiles;++tile){
                put(bytes,offsets+tile*4,pixels+tile*tile_bytes,4);put(bytes,counts+tile*4,tile_bytes,4);
                for(unsigned y=0;y<th;++y)for(unsigned x=0;x<tw;++x){
                    const bool valid=(tile%2)*tw+x<w&&(tile/2)*th+y<h;
                    const auto value=valid?(signed_samples?0x80000001u:0xfffffffeu):123u;
                    put(bytes,pixels+tile*tile_bytes+(y*tw+x)*4,value,4);
                }
            }
            return bytes;
        };
        for(bool signed_samples:{false,true}){
            const auto path=workspace.path/(signed_samples?"signed32.tiff":"unsigned32.tiff");
            write_fixture(path,tiled(signed_samples));
            const auto x=media::observe_image_precision(exe,artifact,workspace.path,path);
            const auto expected_code=signed_samples?-2147483647.:4294967294.;
            require(x.width==19&&x.height==17&&x.bits==32&&x.channels==1&&
                x.domain==(signed_samples?media::PixelDomain::signed_code:media::PixelDomain::unsigned_code)&&
                x.channel[0].count==323&&x.channel[0].minimum==expected_code&&x.channel[0].maximum==expected_code&&
                x.channel[0].mean==expected_code&&x.channel[0].variance==0,"Tiled integer32 exact edge-tile oracle");
        }
        // BigTIFF with 128 Mi pixels, independently compressed 512x512
        // UInt16 tiles. This exceeds the former 100 Mi-pixel cap.
        const auto big_tiff=[](){
            constexpr unsigned w=16384,h=8192,tw=512,th=512,tiles=(w/tw)*(h/th),tags=12;
            constexpr unsigned offsets=16+8+20*tags+8,counts=offsets+tiles*8,pixels=counts+tiles*8;
            auto compressed=from_hex("78daedc20109000000022082fe6fee410b44d3");
            compressed.resize(527);
            const auto suffix=from_hex("5c034704012d");compressed.insert(compressed.end(),suffix.begin(),suffix.end());
            std::vector<std::byte> bytes(pixels+tiles*compressed.size());
            const auto put64=[&](std::size_t at,std::uint64_t value){
                for(unsigned i=0;i<8;++i)bytes[at+i]=static_cast<std::byte>((value>>(i*8))&255u);
            };
            put(bytes,0,0x4949,2);put(bytes,2,43,2);put(bytes,4,8,2);put64(8,16);put64(16,tags);
            const std::array<std::array<unsigned,4>,tags> fields{{
                {256,4,1,w},{257,4,1,h},{258,3,1,16},{259,3,1,8},{262,3,1,1},{277,3,1,1},
                {284,3,1,1},{322,4,1,tw},{323,4,1,th},{324,16,tiles,offsets},{325,16,tiles,counts},{339,3,1,1}}};
            for(std::size_t j=0;j<fields.size();++j){
                const auto at=24+20*j;const auto& field=fields[j];
                put(bytes,at,field[0],2);put(bytes,at+2,field[1],2);put64(at+4,field[2]);put64(at+12,field[3]);
            }
            for(unsigned tile=0;tile<tiles;++tile){
                const auto offset=pixels+tile*compressed.size();
                put64(offsets+tile*8,offset);put64(counts+tile*8,compressed.size());
                std::copy(compressed.begin(),compressed.end(),bytes.begin()+static_cast<std::ptrdiff_t>(offset));
            }
            return bytes;
        };
        const auto big_bytes=big_tiff();
        require(!media::is_raw_candidate(big_bytes),"BigTIFF raster classification");
        auto raw_big=big_bytes;put(raw_big,24+4*20+12,32803,2);
        require(media::is_raw_candidate(raw_big),"BigTIFF CFA classification");
        const auto big_path=workspace.path/"large-tiled.tif";write_fixture(big_path,big_bytes);
        const auto big_before=media::fingerprint(big_path);
        const auto big=media::observe_image_precision(exe,artifact,workspace.path,big_path,0,
            {256*1024*1024,120000,media::WorkerIsolation::app_container});
        require(big.width==16384&&big.height==8192&&big.bits==16&&big.channel[0].count==134217728ull&&
            big.channel[0].minimum==1025&&big.channel[0].maximum==1025&&big.channel[0].variance==0,"BigTIFF 128 Mi-pixel bounded oracle");
        require(media::fingerprint(big_path).sha256==big_before.sha256,"BigTIFF source unchanged");
        // Independent tiled CFA DNG: 19 x 17 samples, 16 x 16 tiles.
        // The edge padding is 4095, while all visible samples are 1025.
        const auto tiled_raw=[](){
            constexpr unsigned w=19,h=17,tw=16,th=16,tiles=4,tags=17;
            constexpr unsigned offsets=8+2+tags*12+4,counts=offsets+tiles*4,pixels=counts+tiles*4,tile_bytes=tw*th*2;
            std::vector<std::byte> bytes(pixels+tiles*tile_bytes);
            put(bytes,0,0x4949,2);put(bytes,2,42,2);put(bytes,4,8,4);put(bytes,8,tags,2);
            const std::array<std::array<unsigned,4>,tags> fields{{
                {254,4,1,0},{256,4,1,w},{257,4,1,h},{258,3,1,16},{259,3,1,1},{262,3,1,32803},
                {274,3,1,6},{277,3,1,1},{284,3,1,1},{322,4,1,tw},{323,4,1,th},
                {324,4,tiles,offsets},{325,4,tiles,counts},{33421,3,2,0x00020002},{33422,1,4,0x02010100},
                {50706,1,4,0x00000401},{50717,4,1,4095}}};
            for(std::size_t j=0;j<fields.size();++j){
                const auto at=10+12*j;const auto& field=fields[j];
                put(bytes,at,field[0],2);put(bytes,at+2,field[1],2);put(bytes,at+4,field[2],4);put(bytes,at+8,field[3],4);
            }
            for(unsigned tile=0;tile<tiles;++tile){
                put(bytes,offsets+tile*4,pixels+tile*tile_bytes,4);put(bytes,counts+tile*4,tile_bytes,4);
                for(unsigned y=0;y<th;++y)for(unsigned x=0;x<tw;++x){
                    const bool visible=(tile%2)*tw+x<w&&(tile/2)*th+y<h;
                    put(bytes,pixels+tile*tile_bytes+(y*tw+x)*2,visible?1025u:4095u,2);
                }
            }
            return bytes;
        };
        const auto tile_raw_path=workspace.path/"tile.dng";
        const auto tile_raw=tiled_raw();write_fixture(tile_raw_path,tile_raw);
        const auto tile_sensor=media::observe_image_precision(exe,artifact,workspace.path,tile_raw_path);
        require(tile_sensor.domain==media::PixelDomain::raw_unsigned_sensor&&tile_sensor.width==19&&tile_sensor.height==17&&
            tile_sensor.white_code==4095&&tile_sensor.orientation==6&&tile_sensor.channel[0].count==323&&
            tile_sensor.channel[0].minimum==1025&&tile_sensor.channel[0].maximum==1025&&tile_sensor.channel[0].variance==0,
            "CFA edge tile, raw orientation and unmodified code oracle");
        auto overlapping=tile_raw;
        constexpr unsigned tile_offsets=8+2+17*12+4;
        put(overlapping,tile_offsets+4,tile_offsets+4*8,4);
        const auto overlap_path=workspace.path/"overlap.dng";write_fixture(overlap_path,overlapping);
        rejects([&]{static_cast<void>(media::observe_image_precision(exe,artifact,workspace.path,overlap_path));});
        // Pack two 12-bit values per three bytes, independently of the decoder.
        auto packed=dng_fixture(0);
        constexpr unsigned packed_w=128,packed_h=96,packed_row=packed_w*3/2;
        constexpr unsigned packed_ifd=8+2+25*12+4;
        constexpr unsigned packed_data=packed_ifd+20+20+72+24;
        put(packed,10+3*12+8,12,2);
        put(packed,10+11*12+8,packed_row*packed_h,4);
        packed.resize(packed_data+packed_row*packed_h);
        for(unsigned i=0;i<packed_row*packed_h;i+=3){
            packed[packed_data+i]=std::byte{0x12};packed[packed_data+i+1]=std::byte{0x3a};packed[packed_data+i+2]=std::byte{0xbc};
        }
        const auto packed_path=workspace.path/"packed12.dng";write_fixture(packed_path,packed);
        const auto packed_sensor=media::observe_image_precision(exe,artifact,workspace.path,packed_path);
        require(packed_sensor.bits==12&&packed_sensor.channel[0].count==packed_w*packed_h&&
            packed_sensor.channel[0].minimum==291&&packed_sensor.channel[0].maximum==2748&&
            std::abs(packed_sensor.channel[0].mean-1519.5)<1e-9,"Packed 12-bit CFA exact sample oracle");
        const auto raw_path=workspace.path/"precision.dng";
        write_fixture(raw_path,dng_dark);
        const auto sensor=media::observe_image_precision(exe,artifact,workspace.path,raw_path);
        require(sensor.domain==media::PixelDomain::raw_unsigned_sensor&&sensor.width==128&&sensor.height==96&&
            sensor.channels==1&&sensor.bits==16&&sensor.channel[0].count==128*96&&sensor.channel[0].minimum==512&&
            sensor.channel[0].maximum==512&&sensor.channel[0].mean==512&&sensor.channel[0].variance==0,"RAW exact sensor code oracle");
        const auto color_dark=media::observe_image_precision(exe,artifact,workspace.path,raw_path,0,
            {1024ull*1024*1024,120000,media::WorkerIsolation::app_container},{},true);
        const auto bright_path=workspace.path/"bright.dng";write_fixture(bright_path,dng_bright);
        const auto color_bright=media::observe_image_precision(exe,artifact,workspace.path,bright_path,0,
            {1024ull*1024*1024,120000,media::WorkerIsolation::app_container},{},true);
        require(color_dark.domain==media::PixelDomain::camera_linear_render&&color_bright.domain==color_dark.domain&&
            color_dark.light.basis==media::LightBasis::camera_linear_srgb&&color_bright.light.luminance.mean>color_dark.light.luminance.mean,
            "Camera matrix linear exposure ordering");
        rejects([&]{static_cast<void>(media::observe_image_precision(exe,artifact,workspace.path,raw_path,1));});
        const auto large_path=workspace.path/"large.dng";
        write_fixture(large_path,dng_fixture(1025,4200,4200));
        const auto large_before=media::fingerprint(large_path);
        require(large_before.identity.size>media::bmp_ipc_limit,"Large RAW fixture exceeds legacy input limit");
        const auto large=media::observe_image_precision(exe,artifact,workspace.path,large_path);
        require(large.width==4200&&large.height==4200&&large.channel[0].count==4200ull*4200&&
            large.channel[0].minimum==1025&&large.channel[0].maximum==1025&&large.channel[0].variance==0,"Large RAW exact full sensor oracle");
        require(media::fingerprint(large_path).sha256==large_before.sha256,"Large RAW source unchanged");
        constexpr std::size_t raw_rgb_bytes=128*96*3;
        const media::WorkerLimits raw_limits{256*1024*1024,30000,media::WorkerIsolation::app_container};
        const auto dark=media::decode_bmp_in_worker(exe,artifact,workspace.path,dng_dark,raw_rgb_bytes,raw_limits);
        const auto bright=media::decode_bmp_in_worker(exe,artifact,workspace.path,dng_bright,raw_rgb_bytes,raw_limits);
        require(dark.dimensions.width==128&&dark.dimensions.height==96&&bright.dimensions.width==128&&
            bright.dimensions.height==96&&dark.rgb.size()==raw_rgb_bytes&&bright.rgb.size()==raw_rgb_bytes,
            "DNG full sensor geometry");
        const auto center_mean=[](const media::DecodedImage& image){
            std::uint64_t sum=0;
            for(unsigned y=16;y<80;++y)for(unsigned x=16;x<112;++x)
                for(unsigned channel=0;channel<3;++channel)
                    sum+=std::to_integer<unsigned>(image.rgb[(y*128+x)*3+channel]);
            return static_cast<double>(sum)/(64*96*3);
        };
        require(center_mean(dark)>0&&center_mean(bright)>center_mean(dark)+20,"Independent RAW exposure ordering");
        require(media::decode_bmp_in_worker(exe,artifact,workspace.path,dng_dark,raw_rgb_bytes,raw_limits).rgb==dark.rgb,
            "Deterministic RAW rendering");
        rejects([&]{static_cast<void>(media::decode_bmp_in_worker(exe,artifact,workspace.path,dng_dark,raw_rgb_bytes-1,raw_limits));});
        rejects([&]{static_cast<void>(media::decode_bmp_in_worker(exe,artifact,workspace.path,std::span(dng_dark).first(1024),raw_rgb_bytes,raw_limits));});
        auto ppm=from_hex("50360a3420340a3235350a");
        for(unsigned pixel=0;pixel<16;++pixel){
            ppm.push_back(std::byte{40});ppm.push_back(std::byte{120});ppm.push_back(std::byte{200});
        }
        const auto webp=from_hex("524946461e000000574542505650384c110000002f03c000000750bca214b9ff8188e87f0000");
        const auto jp2=from_hex("0000000c6a5020200d0a870a00000014667479706a703220000000006a7032200000002d6a703268000000166968647200000004000000040003070700000000000f636f6c7201000000000010000000a06a703263ff4fff51002f000000000004000000040000000000000000000000040000000400000000000000000003070101070101070101ff52000c00000001000204040001ff5c000a4040484850484850ff640025000143726561746564206279204f70656e4a5045472076657273696f6e20322e352e34ff90000a0000000000220001ff93cfb40805c9c1f20107cfb408044f808080808080ffd9");
        const auto tga=from_hex("000002000000000000000000040004001800c87828c87828c87828c87828c87828c87828c87828c87828c87828c87828c87828c87828c87828c87828c87828c87828000000000000000054525545564953494f4e2d5846494c452e00");
        for(const auto* bytes:{static_cast<const std::vector<std::byte>*>(&ppm),&webp,&jp2,&tga}){
            const auto extended=media::decode_bmp_in_worker(exe,artifact,workspace.path,*bytes,48,
                {256*1024*1024,30000,media::WorkerIsolation::app_container});
            require(extended.dimensions.width==4&&extended.dimensions.height==4&&extended.rgb.size()==48,"Extended format geometry");
            const std::array<unsigned,3> oracle{40,120,200};
            for(std::size_t k=0;k<extended.rgb.size();++k)
                require(std::to_integer<unsigned>(extended.rgb[k])==oracle[k%3],"Extended lossless pixel oracle");
        }
#else
        rejects([&]{static_cast<void>(media::decode_bmp_in_worker(exe,artifact,workspace.path,dng_dark,128*96*3));});
#endif
        const auto abnormal=std::filesystem::path(argv[2]);
        const auto abnormal_fp=media::fingerprint(abnormal);
        const media::ArtifactExpectation abnormal_artifact{abnormal_fp.identity.size,abnormal_fp.sha256};
        auto attempt=[&](unsigned mode,media::WorkerLimits limits={},std::stop_token stop={}){
            const std::array input{static_cast<std::byte>(mode)};
            return media::decode_bmp_in_worker(abnormal,abnormal_artifact,workspace.path,input,12,limits,stop);
        };
        for(unsigned mode:{1u,2u,4u,5u,6u})rejects([&]{static_cast<void>(attempt(mode));});
        media::WorkerLimits short_limit{};short_limit.timeout_ms=500;
        bool timeout_after_ready=false;
        try{static_cast<void>(attempt(3,short_limit));}
        catch(const std::runtime_error& e){timeout_after_ready=std::string_view(e.what())=="Decoder timed out after initialization";}
        require(timeout_after_ready,"Worker did not reach the intentional timeout checkpoint");
        std::stop_source stop;
        std::jthread cancel([&]{std::this_thread::sleep_for(std::chrono::milliseconds(100));stop.request_stop();});
        bool cancelled=false;
        try{static_cast<void>(attempt(3,{},stop.get_token()));}catch(const media::Cancelled&){cancelled=true;}
        cancel.join();require(cancelled,"Worker cancellation not observed");
        const auto sentinel=workspace.path/"sentinel.txt";
        {std::ofstream out(sentinel);out<<"unchanged";}
        const auto before=media::fingerprint(sentinel);
        require(attempt(7).rgb.size()==3,"Low integrity write denial fixture failed");
        require(media::fingerprint(sentinel).sha256==before.sha256,"Workspace sentinel changed");
        require(media::decode_bmp_in_worker(exe,artifact,workspace.path,b,12).rgb==expected,
            "Normal decoder failed after abnormal workers");
#endif
        std::cout<<"Bounded BMP decoding tests passed.\n";return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
