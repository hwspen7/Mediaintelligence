#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>

namespace media::color {
using RGB=std::array<double,3>;
using RGBA=std::array<double,4>;
using Matrix=std::array<RGB,3>;
inline constexpr double pq_m1=2610./16384.,pq_m2=2523./32.;
inline constexpr double pq_c1=3424./4096.,pq_c2=2413./128.,pq_c3=2392./128.;
inline constexpr double hlg_a=.17883277,hlg_b=1.-4.*hlg_a,hlg_c=.55991073;

inline void unit(double v){
    if(!std::isfinite(v)||v<0||v>1)throw std::invalid_argument("Invalid normalized color sample");
}
inline void finite(const RGB& v){
    for(double x:v)if(!std::isfinite(x))throw std::invalid_argument("Nonfinite color sample");
}
// SMPTE ST 2084 / BT.2100, absolute display luminance in cd/m^2.
inline double pq_eotf(double signal){
    unit(signal);
    const auto p=std::pow(signal,1./pq_m2);
    return 10000.*std::pow(std::max(0.,p-pq_c1)/(pq_c2-pq_c3*p),1./pq_m1);
}
inline double pq_inverse_eotf(double nits){
    if(!std::isfinite(nits)||nits<0||nits>10000)
        throw std::invalid_argument("PQ luminance exceeds reference range");
    const auto p=std::pow(nits/10000.,pq_m1);
    return std::pow((pq_c1+pq_c2*p)/(1.+pq_c3*p),pq_m2);
}
inline double hlg_inverse_oetf(double signal){
    unit(signal);
    return signal<=.5?signal*signal/3.:std::min(1.,(std::exp((signal-hlg_c)/hlg_a)+hlg_b)/12.);
}
inline double hlg_oetf(double scene){
    unit(scene);
    return scene<=1./12.?std::sqrt(3.*scene):hlg_a*std::log(12.*scene-hlg_b)+hlg_c;
}
// Reference zero-black-level HLG OOTF, BT.2020 primaries. Not a claim
// of display calibration or ambient-light compensation.
inline RGB hlg_display(RGB encoded,double peak_nits){
    if(!std::isfinite(peak_nits)||peak_nits<400||peak_nits>2000)
        throw std::invalid_argument("Unsupported HLG reference display peak");
    for(auto& c:encoded)c=hlg_inverse_oetf(c);
    const auto y=.2627*encoded[0]+.6780*encoded[1]+.0593*encoded[2];
    if(y==0)return {};
    const auto gamma=1.2+.42*std::log10(peak_nits/1000.);
    const auto gain=peak_nits*std::pow(y,gamma-1.);
    for(auto& c:encoded)c*=gain;
    return encoded;
}

inline double srgb_linear(double signal){
    unit(signal);
    return signal<=.04045?signal/12.92:std::pow((signal+.055)/1.055,2.4);
}
inline double bt709_linear(double signal){
    unit(signal);
    return signal<.081?signal/4.5:std::pow((signal+.099)/1.099,1./.45);
}
inline double bt2020_linear(double signal){
    unit(signal);
    constexpr double alpha=1.09929682680944,beta=.018053968510807;
    return signal<4.5*beta?signal/4.5:std::pow((signal+alpha-1)/alpha,1./.45);
}

struct Nclx {
    std::uint16_t primaries{},transfer{},matrix{};
    bool full_range{};
};
inline RGB multiply(const Matrix& m,const RGB& v){
    RGB out{};
    for(std::size_t i=0;i<3;++i)
        for(std::size_t j=0;j<3;++j)out[i]+=m[i][j]*v[j];
    return out;
}
inline Matrix rgb_to_xyz(std::uint16_t primaries){
    // D65 RGB-to-XYZ matrices for BT.709, BT.2020 and Display P3.
    switch(primaries){
        case 1:return {{{.4123907992659595,.3575843393838780,.1804807884018343},
            {.2126390058715104,.7151686787677560,.0721923153607337},
            {.0193308187155919,.1191947797946259,.9505321522496607}}};
        case 9:return {{{.6369580483012914,.1446169035862083,.1688809751641721},
            {.2627002120112671,.6779980715188708,.0593017164698620},
            {0.,.0280726930490874,1.060985057710791}}};
        case 12:return {{{.4865709486482162,.2656676931690930,.1982172852343625},
            {.2289745640697488,.6917385218365064,.0792869140937450},
            {0.,.0451133818589026,1.043944368900976}}};
        default:throw std::invalid_argument("Unsupported NCLX primaries; no implicit fallback");
    }
}
inline Matrix inverse_matrix(Matrix a){
    Matrix b{{{1,0,0},{0,1,0},{0,0,1}}};
    for(unsigned i=0;i<3;++i){
        unsigned pivot=i;
        for(unsigned j=i+1;j<3;++j)if(std::abs(a[j][i])>std::abs(a[pivot][i]))pivot=j;
        if(!std::isfinite(a[pivot][i])||std::abs(a[pivot][i])<1e-10)
            throw std::runtime_error("Singular color primary matrix");
        std::swap(a[i],a[pivot]);std::swap(b[i],b[pivot]);
        const auto d=a[i][i];
        for(unsigned k=0;k<3;++k){a[i][k]/=d;b[i][k]/=d;}
        for(unsigned j=0;j<3;++j)if(j!=i){
            const auto factor=a[j][i];
            for(unsigned k=0;k<3;++k){a[j][k]-=factor*a[i][k];b[j][k]-=factor*b[i][k];}
        }
    }
    for(const auto& row:b)finite(row);
    return b;
}
inline RGB xyz_to_bt709(RGB xyz){
    finite(xyz);
    constexpr Matrix inverse{{{3.2409699419045226,-1.537383177570094,-.4986107602930034},
        {-.9692436362808796,1.8759675015077202,.0415550574071756},
        {.0556300796969937,-.2039769588889765,1.0569715142428786}}};
    return multiply(inverse,xyz);
}
inline RGB convert_to_bt709(RGB linear,std::uint16_t primaries){
    finite(linear);
    return xyz_to_bt709(multiply(rgb_to_xyz(primaries),linear));
}

// CIE xy primary coordinates may be imaginary (e.g. ACES AP0).
// Only the white point is required to lie inside the physical xy triangle.
inline Matrix chromaticities_to_bt709(const std::array<float,8>& xy){
    for(auto v:xy)if(!std::isfinite(v)||std::abs(v)>4)
        throw std::runtime_error("Invalid EXR chromaticity coordinate");
    const double wx=xy[6],wy=xy[7];
    if(wx<=0||wy<=1e-6||wx+wy>=1)throw std::runtime_error("Invalid EXR white point");
    Matrix primaries{};
    for(unsigned c=0;c<3;++c){
        const double x=xy[2*c],y=xy[2*c+1];
        primaries[0][c]=x;primaries[1][c]=y;primaries[2][c]=1-x-y;
    }
    const RGB white{wx/wy,1.,(1-wx-wy)/wy};
    const auto scale=multiply(inverse_matrix(primaries),white);
    for(unsigned r=0;r<3;++r)for(unsigned c=0;c<3;++c)primaries[r][c]*=scale[c];
    // Bradford chromatic adaptation from declared white to D65.
    constexpr Matrix bradford{{{.8951,.2664,-.1614},{-.7502,1.7135,.0367},{.0389,-.0685,1.0296}}};
    const auto inverse=inverse_matrix(bradford);
    const auto src=multiply(bradford,white);
    const auto dst=multiply(bradford,{.3127/.3290,1.,(1.-.3127-.3290)/.3290});
    for(double v:src)if(v<=1e-8)throw std::runtime_error("Unsupported adaptation white");
    Matrix result{};
    for(unsigned c=0;c<3;++c){
        RGB xyz{primaries[0][c],primaries[1][c],primaries[2][c]};
        auto cone=multiply(bradford,xyz);
        for(unsigned k=0;k<3;++k)cone[k]*=dst[k]/src[k];
        const auto rgb=xyz_to_bt709(multiply(inverse,cone));
        for(unsigned k=0;k<3;++k)result[k][c]=rgb[k];
    }
    for(const auto& row:result)for(auto v:row)
        if(!std::isfinite(v)||std::abs(v)>1000.)throw std::runtime_error("Unstable color primary transform");
    return result;
}
// Code-value normalization and non-constant-luminance matrix transform.
// Input order is Y,Cb,Cr for matrix !=0, R,G,B for matrix 0.
// Preserve out-of-gamut and legal-headroom values; callers must choose
// a policy before evaluating unit-domain transfer functions.
inline RGB decode_codes(const std::array<std::uint32_t,3>& code,unsigned depth,Nclx spec){
    if(depth<8||depth>16)throw std::invalid_argument("Unsupported NCLX code depth");
    const auto maximum=(1u<<depth)-1u;
    for(auto value:code)if(value>maximum)throw std::invalid_argument("NCLX code out of range");
    const auto scale=static_cast<double>(1u<<(depth-8));
    const auto signal=[&](std::uint32_t v){
        return spec.full_range?static_cast<double>(v)/maximum:(v-16.*scale)/(219.*scale);
    };
    if(spec.matrix==0)return {signal(code[0]),signal(code[1]),signal(code[2])};
    const auto y=signal(code[0]);
    const auto chroma=[&](std::uint32_t v){
        return spec.full_range?(static_cast<double>(v)-static_cast<double>(1u<<(depth-1)))/maximum:
            (v-128.*scale)/(224.*scale);
    };
    const auto cb=chroma(code[1]),cr=chroma(code[2]);
    double kr{},kb{};
    switch(spec.matrix){
        case 1:kr=.2126;kb=.0722;break;
        case 5:case 6:kr=.299;kb=.114;break;
        case 9:kr=.2627;kb=.0593;break;
        default:throw std::invalid_argument("Unsupported NCLX matrix; no implicit fallback");
    }
    const auto r=y+2.*(1.-kr)*cr,b=y+2.*(1.-kb)*cb;
    return {r,(y-kr*r-kb*b)/(1.-kr-kb),b};
}
inline RGB display_linear_nits(RGB signal,Nclx spec,double sdr_white=100.,double hlg_peak=1000.){
    static_cast<void>(rgb_to_xyz(spec.primaries));
    for(auto c:signal)unit(c);
    if(spec.transfer==18){
        if(spec.primaries!=9)throw std::invalid_argument("HLG reference OOTF requires BT.2020 primaries");
        return hlg_display(signal,hlg_peak);
    }
    if(spec.transfer==16){
        for(auto& c:signal)c=pq_eotf(c);
        return signal;
    }
    if(!std::isfinite(sdr_white)||sdr_white<=0||sdr_white>10000)
        throw std::invalid_argument("Invalid SDR reference white");
    for(auto& c:signal){
        switch(spec.transfer){
            case 1:case 6:c=bt709_linear(c);break;
            case 8:break;
            case 13:c=srgb_linear(c);break;
            case 14:case 15:c=bt2020_linear(c);break;
            default:throw std::invalid_argument("Unsupported NCLX transfer; no implicit fallback");
        }
        c*=sdr_white;
    }
    return signal;
}

// Explicit smooth shoulder, not BT.2390 or a calibrated display pipeline.
// Identity below knee; monotonic, continuous first derivative at knee;
// maps source_peak to target_peak exactly. Preserves RGB ratios before
// a caller-selected gamut mapping step.
inline RGB tone_map(RGB nits,std::uint16_t primaries,double source_peak,double target_peak,double knee){
    finite(nits);
    if(!std::isfinite(source_peak)||!std::isfinite(target_peak)||!std::isfinite(knee)||
        source_peak<target_peak||target_peak<=0||knee<0||knee>=target_peak)
        throw std::invalid_argument("Invalid tone-map luminance policy");
    const auto measured=multiply(rgb_to_xyz(primaries),nits)[1];
    if(!std::isfinite(measured)||measured<0||measured>source_peak*(1.+1e-12))
        throw std::invalid_argument("Luminance outside tone-map source range");
    const auto y=std::min(measured,source_peak);
    if(y<=knee||source_peak==target_peak)return nits;
    const auto span=source_peak-knee,range=target_peak-knee;
    const auto x=y-knee;
    const auto mapped=knee+x/(1.+x*(span-range)/(span*range));
    for(auto& c:nits)c*=mapped/y;
    finite(nits);
    return nits;
}
inline double srgb_signal(double linear){
    unit(linear);
    return std::clamp(linear<=.0031308?12.92*linear:1.055*std::pow(linear,1./2.4)-.055,0.,1.);
}
// Composite in linear light, not in gamma-coded sample space.
inline double composite_srgb(double signal,double alpha,double background=1.){
    unit(alpha);unit(background);
    if(alpha==1.){unit(signal);return signal;}
    return srgb_signal(srgb_linear(signal)*alpha+srgb_linear(background)*(1.-alpha));
}
inline RGB nclx_review_rgb(RGB signal,Nclx spec,double alpha=1.){
    unit(alpha);
    auto nits=display_linear_nits(signal,spec);
    if(spec.transfer==16||spec.transfer==18)
        nits=tone_map(nits,spec.primaries,spec.transfer==16?10000.:1000.,100.,60.);
    auto linear=convert_to_bt709(nits,spec.primaries);
    for(auto& c:linear)c=srgb_signal(std::clamp(c/100.,0.,1.)*alpha+1.-alpha);
    return linear;
}
inline RGBA unpremultiply(RGBA pixel){
    for(auto v:pixel)if(!std::isfinite(v))throw std::invalid_argument("Nonfinite alpha sample");
    unit(pixel[3]);
    if(pixel[3]==0)return {0.,0.,0.,0.};
    for(std::size_t i=0;i<3;++i){
        pixel[i]/=pixel[3];
        if(!std::isfinite(pixel[i]))throw std::invalid_argument("Alpha conversion overflow");
    }
    return pixel;
}
} // namespace media::color
