#pragma once
#include "color_management/icc_profile.hpp"
#include <lcms2.h>
#include <cmath>
#include <memory>

namespace media::color {
enum class Model {gray,rgb,cmyk};
inline unsigned channels(Model m){
    switch(m){case Model::gray:return 1;case Model::rgb:return 3;case Model::cmyk:return 4;}
    throw std::invalid_argument("Unknown ICC sample model");
}
class LcmsTransform {
    struct ContextDeleter {void operator()(void* p)const noexcept{cmsDeleteContext(static_cast<cmsContext>(p));}};
    struct ProfileDeleter {void operator()(void* p)const noexcept{cmsCloseProfile(p);}};
    struct TransformDeleter {void operator()(void* p)const noexcept{cmsDeleteTransform(p);}};
    std::unique_ptr<void,ContextDeleter> context_;
    std::unique_ptr<void,ProfileDeleter> source_,destination_;
    std::unique_ptr<void,TransformDeleter> transform_;
    Model model_;
    bool floating_{};
public:
    explicit LcmsTransform(std::span<const std::byte> profile,Model model,
        unsigned intent=INTENT_RELATIVE_COLORIMETRIC,bool floating=false):model_(model),floating_(floating){
        const auto info=validate_icc(profile);
        const auto expected=model==Model::gray?"GRAY":model==Model::rgb?"RGB ":"CMYK";
        if(!signature_is(info.color_space,expected)||intent>INTENT_ABSOLUTE_COLORIMETRIC)
            throw std::invalid_argument("ICC source model or rendering intent mismatch");
        context_.reset(cmsCreateContext(nullptr,nullptr));
        if(!context_)throw std::runtime_error("Cannot create ICC transform context");
        auto ctx=static_cast<cmsContext>(context_.get());
        source_.reset(cmsOpenProfileFromMemTHR(ctx,profile.data(),static_cast<cmsUInt32Number>(profile.size())));
        destination_.reset(cmsCreate_sRGBProfileTHR(ctx));
        if(!source_||!destination_)throw std::runtime_error("Cannot open ICC source or destination");
        if(floating&&model==Model::cmyk)throw std::invalid_argument("Float CMYK domain is not qualified");
        const auto in=floating?(model==Model::gray?TYPE_GRAY_FLT:TYPE_RGB_FLT):
            (model==Model::gray?TYPE_GRAY_16:model==Model::rgb?TYPE_RGB_16:TYPE_CMYK_16);
        const auto color_space=model==Model::gray?cmsSigGrayData:model==Model::rgb?cmsSigRgbData:cmsSigCmykData;
        if(cmsGetColorSpace(source_.get())!=color_space||!cmsIsIntentSupported(source_.get(),intent,LCMS_USED_AS_INPUT))
            throw std::runtime_error("ICC model or intent unsupported by profile");
        transform_.reset(cmsCreateTransformTHR(ctx,source_.get(),in,destination_.get(),TYPE_RGB_DBL,
            intent,cmsFLAGS_NOOPTIMIZE|cmsFLAGS_NOCACHE));
        if(!transform_)throw std::runtime_error("Cannot create ICC device-to-sRGB transform");
    }
    void convert(std::span<const std::uint16_t> input,std::span<double> output){
        const auto n=channels(model_);
        if(floating_||input.empty()||input.size()%n||input.size()/n>65536||
            output.size()!=input.size()/n*3)
            throw std::invalid_argument("ICC transform batch geometry");
        cmsDoTransform(transform_.get(),input.data(),output.data(),static_cast<cmsUInt32Number>(input.size()/n));
        for(auto sample:output)if(!std::isfinite(sample))throw std::runtime_error("Nonfinite ICC output");
    }
    void convert_float(std::span<const float> input,std::span<double> output){
        const auto n=channels(model_);
        if(!floating_||input.empty()||input.size()%n||input.size()/n>65536||
            output.size()!=input.size()/n*3)throw std::invalid_argument("Float ICC batch geometry");
        for(float v:input)if(!std::isfinite(v))throw std::invalid_argument("Nonfinite ICC input");
        cmsDoTransform(transform_.get(),input.data(),output.data(),static_cast<cmsUInt32Number>(input.size()/n));
        for(double v:output)if(!std::isfinite(v))throw std::runtime_error("Nonfinite float ICC output");
    }
};
}
