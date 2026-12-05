#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QJsonArray>
#include <vector>
#include <QString>
#include <QSet>
#include <functional>
#include <limits>
namespace dashboard_image_evidence {
using U=quint64;
struct Evidence{
    QString format,scope="Unrecognized",transfer;
    QSet<QString> tags;
    bool complete{},malformed{},limited{};
    QJsonObject json()const{
        QJsonObject out{{"format",format},{"scope",scope},{"complete",complete},{"malformed",malformed},{"limited",limited},{"transfer",transfer}};
        QJsonArray values;for(const auto& tag:tags)values.append(tag);out["tags"]=values;return out;
    }
};
using Reader=std::function<QByteArray(U,qsizetype)>;
inline U integer(const QByteArray& b,qsizetype at,int n,bool little=false){
    if(at<0||n<1||n>8||at>b.size()-n)return 0;
    U v=0;for(int k=0;k<n;++k)v=(v<<8)|static_cast<unsigned char>(b[at+(little?n-1-k:k)]);return v;
}
inline QString transfer(U n){switch(n){case 16:return "PQ";case 18:return "HLG";case 8:return "Linear";case 1:case 4:case 5:case 6:case 7:case 13:case 14:case 15:return "Declared SDR";default:return {};}}
inline Evidence inspect(U length,const Reader& read){
    Evidence e;U queries=0;bool io_failed=false;
    const auto get=[&](U at,qsizetype n)->QByteArray{
        if(n<0||n>65536||at>length||static_cast<U>(n)>length-at){io_failed=true;return {};}
        if(++queries>262144){e.limited=true;return {};}
        auto b=read(at,n);if(b.size()!=n){io_failed=true;return {};}return b;
    };
    const auto header=get(0,static_cast<qsizetype>(qMin<U>(length,32)));
    if(header.size()<4)return e;
    const auto mark=[&](const QString& name){e.tags.insert(name);};
    const auto declare=[&](U code){const auto t=transfer(code);if(!t.isEmpty())e.transfer=e.transfer.isEmpty()||e.transfer==t?t:QString("Mixed declarations");};
    if(header.startsWith("\x89PNG\r\n\x1a\n")){
        e.format="PNG";e.scope="PNG chunk structure";U at=8;bool ihdr=false,idat=false,end=false;
        while(at<length&&!e.limited){
            const auto h=get(at,8);if(h.size()!=8)break;const U n=integer(h,0,4);const auto kind=h.mid(4,4);
            if(length-at<12||n>length-at-12){e.malformed=true;break;}
            if(!ihdr){if(kind!="IHDR"||n!=13){e.malformed=true;break;}ihdr=true;}
            if(kind=="IDAT")idat=true;
            else if(kind=="iCCP")mark("ICC");
            else if(kind=="eXIf")mark("EXIF");
            else if(kind=="tEXt"||kind=="zTXt"||kind=="iTXt")mark("Text");
            else if(kind=="sRGB"){declare(13);mark("sRGB");}
            else if(kind=="cICP"&&n==4){const auto p=get(at+8,4);if(p.size()==4){declare(integer(p,1,1));mark("CICP");}}
            else if(kind=="mDCV")mark("Mastering display");
            else if(kind=="cLLI")mark("Content light");
            at+=n+12;
            if(kind=="IEND"){end=n==0&&at==length&&idat;break;}
        }
        e.complete=end&&!io_failed&&!e.limited&&!e.malformed;
        if(!end&&!io_failed&&!e.limited)e.malformed=true;
    }else if(header.startsWith("\xff\xd8")){
        e.format="JPEG";e.scope="JPEG marker metadata before scan";U at=2;bool sos=false;
        while(at<length&&!e.limited){
            const auto b=get(at,1);if(b.size()!=1||static_cast<unsigned char>(b[0])!=255){e.malformed=true;break;}
            ++at;QByteArray code;do{code=get(at,1);++at;}while(code.size()==1&&static_cast<unsigned char>(code[0])==255&&!e.limited);
            if(code.size()!=1)break;
            const auto marker=static_cast<unsigned char>(code[0]);
            if(marker==0xd9)break;
            if(marker==0xda){sos=true;break;}
            if(marker==0||marker==0xd8||marker==0x01||(marker>=0xd0&&marker<=0xd7)){e.malformed=true;break;}
            const auto nbuf=get(at,2);if(nbuf.size()!=2)break;const U n=integer(nbuf,0,2);
            if(n<2||n>length-at){e.malformed=true;break;}
            const auto prefix=get(at+2,static_cast<qsizetype>(qMin<U>(n-2,96)));
            if(marker==0xe1){
                if(prefix.startsWith(QByteArray("Exif\0\0",6)))mark("EXIF");
                else if(prefix.startsWith("http://ns.adobe.com/xap/1.0/"))mark("XMP");
            }else if(marker==0xe2&&prefix.startsWith(QByteArray("ICC_PROFILE\0",12)))mark("ICC");
            else if(marker==0xed&&prefix.startsWith("Photoshop 3.0"))mark("Photoshop/IPTC");
            else if(marker==0xfe)mark("Comment");
            at+=n;
        }
        if(sos&&length>=2){const auto tail=get(length-2,2);if(tail!=QByteArray("\xff\xd9",2))e.scope="JPEG header; terminal EOI not observed";}
        // Entropy-coded scans are deliberately not parsed by the metadata reader.
    }else if(header.startsWith("RIFF")&&header.mid(8,4)=="WEBP"){
        e.format="WebP";e.scope="WebP RIFF structure";const U end=integer(header,4,4,true)+8;
        if(end!=length||end<12)e.malformed=true;
        U at=12;bool image=false;
        while(!e.malformed&&at<end&&!e.limited){
            const auto h=get(at,8);if(h.size()!=8)break;const U n=integer(h,4,4,true),padded=n+(n&1);
            if(end-at<8||padded>end-at-8){e.malformed=true;break;}
            const auto type=h.left(4);
            if(type=="ICCP")mark("ICC");else if(type=="EXIF")mark("EXIF");else if(type=="XMP ")mark("XMP");
            else if(type=="VP8 "||type=="VP8L"||type=="ANMF")image=true;
            at+=8+padded;
        }
        e.complete=at==end&&image&&!e.malformed&&!io_failed&&!e.limited;
    }else if(header.startsWith("II")||header.startsWith("MM")){
        const bool le=header.startsWith("II");const U version=integer(header,2,2,le);
        if(version==42||version==43){
            e.format="TIFF / TIFF-derived";e.scope="TIFF IFD metadata";
            const bool big=version==43;const int unit=big?8:4,entry=big?20:12,count_bytes=big?8:2;
            if(big&&(integer(header,4,2,le)!=8||integer(header,6,2,le)!=0)){e.malformed=true;return e;}
            std::vector<U> pending{integer(header,big?8:4,unit,le)};QSet<U> seen;
            while(!pending.empty()&&!e.limited&&!e.malformed){
                const auto at=pending.back();pending.pop_back();if(!at)continue;
                if(seen.contains(at))continue;if(seen.size()>=4096){e.limited=true;break;}seen.insert(at);
                const auto count=get(at,count_bytes);if(count.size()!=count_bytes)break;const U n=integer(count,0,count_bytes,le);
                if(n>65536){e.limited=true;break;}
                if(at>length||length-at<static_cast<U>(count_bytes+unit)||n>(length-at-static_cast<U>(count_bytes+unit))/static_cast<U>(entry)){e.malformed=true;break;}
                for(U i=0;i<n&&!e.limited;++i){
                    const auto b=get(at+static_cast<U>(count_bytes)+i*static_cast<U>(entry),entry);if(b.size()!=entry)break;
                    const U tag=integer(b,0,2,le),type=integer(b,2,2,le),items=integer(b,4,unit,le),value=integer(b,big?12:8,unit,le);
                    if(tag==34675)mark("ICC");else if(tag==700)mark("XMP");else if(tag==33723)mark("IPTC");else if(tag==50706)mark("DNG");
                    else if(tag==34665||tag==34853||tag==40965||tag==330){
                        if(tag==34665)mark("EXIF");if(tag==34853)mark("GPS");
                        if(items==1&&(type==4||type==13||type==16||type==18))pending.push_back(value);
                        else if(items>1&&(type==4||type==13||type==16||type==18)){
                            const int width=(type==16||type==18)?8:4;
                            if(items>4096){e.limited=true;break;}
                            if(items*static_cast<U>(width)<=static_cast<U>(unit)){
                                for(U j=0;j<items;++j)pending.push_back(integer(b,(big?12:8)+static_cast<qsizetype>(j*static_cast<U>(width)),width,le));
                            }else{
                                const auto pointers=get(value,static_cast<qsizetype>(items*static_cast<U>(width)));
                                if(pointers.size()!=static_cast<qsizetype>(items*static_cast<U>(width)))break;
                                for(U j=0;j<items;++j)pending.push_back(integer(pointers,static_cast<qsizetype>(j*static_cast<U>(width)),width,le));
                            }
                        }
                    }
                    if(pending.size()>8192){e.limited=true;break;}
                }
                const auto next=get(at+static_cast<U>(count_bytes)+n*static_cast<U>(entry),unit);
                if(next.size()==unit)pending.push_back(integer(next,0,unit,le));
            }
            e.complete=!seen.isEmpty()&&pending.empty()&&!e.limited&&!io_failed&&!e.malformed;
        }
    }else if(header.mid(4,4)=="ftyp"||header.mid(4,4)=="JXL "){
        e.format=header.mid(4,4)=="JXL "?"JPEG XL container":"ISO BMFF image";
        e.scope="ISO box metadata (item association not resolved)";
        if(header.mid(4,4)=="ftyp"){
            const auto brand=header.mid(8,4);if(brand=="avif"||brand=="avis")e.format="AVIF";else if(brand=="heic"||brand=="heix"||brand=="mif1"||brand=="msf1")e.format="HEIF";
        }
        std::function<void(U,U,unsigned)> boxes=[&](U at,U end,unsigned depth){
            if(depth>12){e.limited=true;return;}
            while(at<end&&!e.limited&&!e.malformed){
                if(end-at<8){e.malformed=true;return;}const auto b=get(at,8);if(b.size()!=8)return;
                U size=integer(b,0,4),prefix=8;const auto kind=b.mid(4,4);
                if(size==1){const auto x=get(at+8,8);if(x.size()!=8)return;size=integer(x,0,8);prefix=16;}else if(!size)size=end-at;
                if(size<prefix||size>end-at){e.malformed=true;return;}
                const U begin=at+prefix,finish=at+size;
                if(kind=="colr"&&finish-begin>=4){
                    const auto profile=get(begin,static_cast<qsizetype>(qMin<U>(finish-begin,11)));
                    if(profile.startsWith("prof")||profile.startsWith("rICC"))mark("ICC");
                    else if(profile.startsWith("nclx")&&profile.size()>=11){declare(integer(profile,6,2));mark("NCLX");}
                }else if(kind=="Exif")mark("EXIF");
                else if(kind=="xml ")mark("XML/XMP");
                else if(kind=="jumb")mark("JUMBF");
                else if(kind=="brob")mark("Compressed metadata box");
                else if(kind=="mdcv")mark("Mastering display");
                else if(kind=="clli")mark("Content light");
                else if(kind=="meta"&&finish-begin>=4)boxes(begin+4,finish,depth+1);
                else if(kind=="iprp"||kind=="ipco"||kind=="moov"||kind=="trak"||kind=="udta"||kind=="jumb")boxes(begin,finish,depth+1);
                at=finish;
            }
        };
        boxes(0,length,0);
        // Item properties may belong to thumbnails or auxiliary images.
        // Report observed declarations, never certify primary HDR by them alone.
    }else if(header.startsWith("\xff\x0a")){e.format="JPEG XL codestream";e.scope="Codestream signature";}
    else if(header.startsWith("\x76\x2f\x31\x01")){
        e.format="OpenEXR";e.scope="EXR header attributes";
        U at=8;const auto flags=integer(header,4,4,true);const bool multipart=(flags&0x1000u)!=0;
        const auto name=[&](U& offset)->QByteArray{
            QByteArray value;
            for(unsigned k=0;k<256;++k){
                const auto b=get(offset,1);if(b.size()!=1)return {};
                ++offset;if(!b[0])return value;value+=b;
            }
            e.limited=true;return {};
        };
        bool end=false;unsigned parts=0;
        while(at<length&&!e.malformed&&!e.limited&&parts<1024){
            const auto key=name(at);if(io_failed||e.limited)break;
            if(key.isEmpty()){
                ++parts;
                if(!multipart){end=true;break;}
                const auto next=get(at,1);if(next.size()!=1)break;
                if(!next[0]){end=true;break;}continue;
            }
            const auto type=name(at);if(type.isEmpty()||io_failed||e.limited)break;
            const auto b=get(at,4);if(b.size()!=4)break;const auto size=integer(b,0,4,true);at+=4;
            if(size>length-at){e.malformed=true;break;}
            if(key=="chromaticities")mark("Chromaticities");
            else if(key=="whiteLuminance")mark("White luminance");
            else if(key=="iccProfile"||key=="ICCProfile")mark("ICC");
            else if(key=="exif"||key=="EXIF")mark("EXIF");
            else if(key=="xmp"||key=="XMP")mark("XMP");
            else if(key=="owner"||key=="comments"||key=="capDate"||key=="timeCode"||key=="keyCode")mark("Production metadata");
            at+=size;
        }
        e.complete=end&&!io_failed&&!e.malformed&&!e.limited;
    }
    else if(header.startsWith("GIF87a")||header.startsWith("GIF89a")){e.format="GIF";e.scope="GIF signature";}
    else if(header.startsWith("BM")){e.format="BMP";e.scope="BMP signature";}
    else if(header.startsWith("8BPS")){
        e.format="Photoshop";e.scope="PSD/PSB image resources";
        const auto version=integer(header,4,2);U at=26;
        const auto color=get(at,4);if(color.size()==4){
            const auto size=integer(color,0,4);at+=4;
            if(size>length-at)e.malformed=true;
            else{
                at+=size;const auto resource=get(at,4);if(resource.size()==4){
                    const auto amount=integer(resource,0,4);at+=4;
                    if(amount>length-at)e.malformed=true;
                    else{
                        const auto end=at+amount;
                        while(at<end&&!e.limited&&!e.malformed){
                            if(end-at<7){e.malformed=true;break;}
                            const auto prefix=get(at,7);if(prefix.size()!=7)break;
                            if(prefix.left(4)!="8BIM"&&prefix.left(4)!="MeSa"){e.malformed=true;break;}
                            const auto id=integer(prefix,4,2),n=integer(prefix,6,1);
                            const auto name_size=(n+1)+((n+1)&1);
                            if(name_size> end-at-6||end-at-6-name_size<4){e.malformed=true;break;}
                            at+=6+name_size;const auto extent=get(at,4);if(extent.size()!=4)break;
                            const auto bytes=integer(extent,0,4);at+=4;
                            const auto padded=bytes+(bytes&1);if(padded>end-at){e.malformed=true;break;}
                            if(id==1039)mark("ICC");else if(id==1058||id==1059)mark("EXIF");
                            else if(id==1060)mark("XMP");else if(id==1028)mark("IPTC");
                            at+=padded;
                        }
                        e.complete=(version==1||version==2)&&at==end&&!io_failed&&!e.malformed&&!e.limited;
                    }
                }
            }
        }
    }
    else if(header.startsWith("#?RADIANCE")||header.startsWith("#?RGBE")){e.format="Radiance RGBE";e.scope="RGBE signature";e.transfer="Linear radiance encoding";}
    else if(header.startsWith("PF\n")||header.startsWith("Pf\n")){e.format="PFM";e.scope="PFM signature";e.transfer="Floating-point samples";}
    if(io_failed&&!e.format.isEmpty()){e.complete=false;if(!e.limited)e.malformed=true;}
    return e;
}
}
