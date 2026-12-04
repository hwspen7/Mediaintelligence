#pragma once
#include "../analysis_review.hpp"
#include <QHash>
#include <QSet>
#include <QLocale>
#include <cmath>

namespace library_report_format {
// Presentation only. Never change the engine's units, evidence or decisions.
inline QString label(const QString& key){
    static const QHash<QString,QString> names{
        {"audio","Audio properties"},{"channel_quality","Channel analysis"},{"quality","Image quality metrics"},
        {"perceptual","Perceptual diagnostics"},{"temporal_quality","Temporal analysis"},{"frame_cadence","Frame timing"},
        {"native_precision","Native samples"},{"alpha_evidence","Transparency"},{"quality_pyramid","Resolution scales"},
        {"natural_statistics","Local luminance statistics"},{"correlation","Channel correlation"},
        {"visual_projections","Visual projections"},{"black_background","Black background"},{"white_background","White background"},
        {"decoded_seconds","Decoded duration"},{"duration_estimate_seconds","Estimated duration"},{"rate","Sample rate"},
        {"informative_fraction","Informative audio"},{"pcm_rms","RMS amplitude"},{"pcm_peak","Peak amplitude"},
        {"pcm_clipped_fraction","Clipped samples"},{"clipped_fraction","Clipped samples"},{"quiet_fraction","Quiet samples"},
        {"rms","RMS amplitude"},{"peak","Peak amplitude"},{"dc","DC offset"},{"difference_rms","Sample difference RMS"},
        {"block_rms_min","Minimum block RMS"},{"block_rms_max","Maximum block RMS"},{"crest_factor","Crest factor"},
        {"downmix_rms","Downmix RMS"},{"cancellation_ratio","Cancellation ratio"},
        {"audio_sample_domain","Sample representation"},{"sample_domain","Sample representation"},
        {"quality_sample_domain","Quality sample domain"},{"visual_sample_domain","Visual sample domain"},
        {"quality_scope","Analysis coverage"},{"scope","Measurement scope"},{"quality_precision","Calculation precision"},
        {"color_managed","Color managed"},{"color_policy","Color policy"},{"color_domain","Color domain"},
        {"mean_luma","Mean luminance"},{"luma_stddev","Luminance deviation"},{"mean_luma_stddev","Mean luminance deviation"},
        {"laplacian_energy","Laplacian energy"},{"flat_noise_proxy","Flat-region noise estimate"},
        {"block_ratio_proxy","Blocking ratio estimate"},{"block_excess_normalized","Normalized blocking excess"},
        {"blur_reblur","Blur estimate (reblur)"},{"haar_noise_mad","Haar noise (MAD)"},{"weak_grid","Weak grid indicator"},
        {"ringing_proxy","Ringing estimate"},{"sampled_pixels","Analyzed pixels"},{"sample_count","Analyzed frames"},
        {"container_bitrate_estimate_bps","Estimated container bitrate"},{"nominal_fps","Nominal frame rate"},
        {"jitter_mad_ms","Timing jitter (MAD)"},{"sample_period_ms","Sampling interval"},
        {"mean_alpha","Mean opacity"},{"transparent_fraction","Transparent pixels"},{"bits","Sample depth"},
        {"sample_bits","Sample depth"},{"native_bytes","Native sample bytes"},{"finite","Finite samples"},
        {"nan","NaN samples"},{"positive_infinity","Positive infinities"},{"negative_infinity","Negative infinities"},
        {"min","Minimum"},{"max","Maximum"},{"sample_format","Sample encoding"},{"photometric","Color interpretation"},
        {"little_endian","Little-endian byte order"},{"mse","MSE"},{"ssim","SSIM"},{"psnr_db","PSNR"},
        {"ms_ssim","MS-SSIM"},{"gmsd_valid_interior","GMSD (valid interior)"}
    };
    return names.value(key,analysis_review::label(key));
}
inline QString enum_text(const QString& value){
    static const QHash<QString,QString> names{
        {"bounded_float64","64-bit float (bounded)"},{"unit_normalized_float64","64-bit float (unit-normalized)"},
        {"float64_prequantization_review","64-bit float before quantization"},{"rgb8_review","8-bit RGB"},
        {"icc_srgb_prequantization","ICC to sRGB, before quantization"},{"assumed_srgb_prequantization","Assumed sRGB, before quantization"},
        {"single_full_image","Entire image"},{"all_sequence_frames","All sequence frames"},
        {"all_exr_parts_levels_channels","All EXR parts, levels and channels"},{"native_samples_only","Native samples only"},
        {"all_decoded_visible_frames","All decoded visible frames"},{"sampled_full_visible_frames","Sampled full visible frames"},
        {"decoded_normalized_pcm_diagnostics_not_subjective_mos","Decoded PCM diagnostics (not a listening score)"},
        {"sample_domain_not_frame_cadence","Sampled transitions, not frame cadence"},{"decoded_frame_domain","Decoded frame timing"},
        {"decoded_alpha_including_implicit_opaque","Decoded alpha, including implicit opacity"},
        {"native_raw_single_plane","Native RAW sensor plane"},{"native_exr_structured","Native EXR structure"},
        {"native_openexr","Native OpenEXR samples"},{"native_tiff","Native TIFF samples"},
        {"exif_srgb_prequantization","EXIF sRGB before quantization"},{"native_rgb8","Native 8-bit RGB"},
        {"nclx_sdr_prequantization","NCLX SDR before quantization"},{"nclx_pq_prequantization","NCLX PQ before quantization"},
        {"nclx_hlg_prequantization","NCLX HLG before quantization"},
        {"native_dng_cfa_blocks","Native DNG CFA blocks"},{"wic_jxr_decoded_native_codes","Native JPEG XR codes"},
        {"psd_merged_native","Native PSD composite"},{"pfm_scaled_float64","Scaled 64-bit PFM samples"},
        {"rgbe_stored_linear_midpoint","RGBE linear midpoint"},{"rgba16_color_review","16-bit RGBA"},
        {"rgba16_white_review_rgb8","RGBA composited on white, 8-bit RGB"},{"per_frame","Per-frame color"},
        {"professional_rgb16_review_luma","16-bit RGB review luminance"},
        {"native_normalized_y_prime","Normalized native luma (Y')"},{"decoded_sdr_luma","Decoded SDR luma"},
        {"hdr_tone_mapped_srgb16_grid","HDR tone-mapped to 16-bit sRGB"},
        {"professional_sdr_rgb16_review_grid","16-bit SDR RGB"},{"p010_sdr_rgb16_grid","P010 SDR to 16-bit RGB"},
        {"decoded_sdr_rgb8_grid","Decoded 8-bit SDR RGB"}
    };
    const auto found=names.constFind(value);
    if(found!=names.cend())return *found;
    // Only identifier-shaped strings are humanized. Free text remains text.
    static const QRegularExpression token("^[a-z][a-z0-9]*(?:_[a-z0-9]+)+$");
    if(token.match(value).hasMatch()){
        auto text=value;text.replace('_',' ');text[0]=text[0].toUpper();return text;
    }
    return value;
}
inline QString number(double v,int digits=6){
    if(!std::isfinite(v))return "Unavailable";
    if(v==0)return "0";
    return QString::number(v,'g',digits);
}
inline QString scalar(const QString& key,const QJsonValue& value){
    if(value.isNull()||value.isUndefined())return "Unavailable";
    if(value.isBool())return value.toBool()?"Yes":"No";
    if(value.isString()){
        const auto text=enum_text(value.toString()).simplified();
        return text.isEmpty()?QString("Unavailable"):text;
    }
    const double n=value.toDouble();
    if(!std::isfinite(n))return "Unavailable";
    if(key=="color_domain")return analysis_review::color_domain(value.toInt(-1));
    if(key=="sample_format"){
        switch(value.toInt(-1)){
        case 1:return "Unsigned integer";
        case 2:return "Signed integer";
        case 3:return "Floating point";
        default:break;
        }
    }
    if(key=="photometric"){
        switch(value.toInt(-1)){
        case 0:return "Grayscale (white is zero)";
        case 1:return "Grayscale (black is zero)";
        case 2:return "RGB";
        default:break;
        }
    }
    if(key=="rate")return number(n/1000.,7)+" kHz";
    if(key=="decoded_seconds"||key=="duration_estimate_seconds")return QString::number(n,'f',2)+" s";
    if(key=="container_bitrate_estimate_bps")return number(n/1000.)+" kb/s";
    if(key=="width"||key=="height")return number(n,12)+" px";
    if(key=="bits"||key=="sample_bits")return number(n)+" bit";
    if(key=="nominal_fps")return number(n)+" fps";
    if(key=="psnr_db")return number(n)+" dB";
    if(key.endsWith("_ms"))return number(n)+" ms";
    if(key.endsWith("_fraction")&&n>=0&&n<=1)return number(n*100.,5)+"%";
    if(key=="mean_alpha"&&n>=0&&n<=1)return number(n*100.,5)+"%";
    // Keep even very small nonzero readings nonzero; never round them to zero.
    if(std::floor(n)==n&&std::abs(n)<=9007199254740991.)return QLocale(QLocale::English,QLocale::UnitedStates).toString(value.toInteger());
    return number(n);
}
inline bool technical(const QString& key){
    static const QSet<QString> keys{"schema","review_only","mutation_authorized","name_hex","rgb_hex"};
    return keys.contains(key)||key.endsWith("_sha256");
}
inline bool method(const QString& key){
    static const QSet<QString> keys{"quality_scope","scope","sample_domain","audio_sample_domain","quality_sample_domain",
        "visual_sample_domain","quality_precision","color_policy"};
    return keys.contains(key);
}
inline QStringList ordered(const QJsonObject& object){
    static const QStringList order{"width","height","decoded_seconds","duration_estimate_seconds","rate","channels",
        "sample_count","nominal_fps","pcm_peak","pcm_rms","pcm_clipped_fraction","informative_fraction",
        "peak","rms","clipped_fraction","quiet_fraction","crest_factor","dc","difference_rms","block_rms_min","block_rms_max",
        "mean_luma","luma_stddev","mean_luma_stddev","clipped_fraction","laplacian_energy","edge_energy",
        "flat_noise_proxy","block_ratio_proxy","block_excess_normalized","bits","sample_format","finite","min","max","mean","variance",
        "audio","quality","perceptual","channel_quality","temporal_quality","frame_cadence","frames","native_precision",
        "alpha_evidence","natural_statistics","quality_pyramid"};
    QStringList result;
    for(const auto& key:order)if(object.contains(key)&&!result.contains(key))result<<key;
    for(auto it=object.begin();it!=object.end();++it)if(!result.contains(it.key()))result<<it.key();
    return result;
}
inline QString item_label(const QString& key,const QJsonValue& value,qsizetype index){
    if(key=="natural_statistics"&&index<6){
        static const QStringList labels{"Variance (32 px, /8)","Kurtosis (32 px, /32)","Neighbor correlation (32 px, mapped)",
            "Variance (16 px, /8)","Kurtosis (16 px, /32)","Neighbor correlation (16 px, mapped)"};
        return labels[index];
    }
    if(key=="correlation")return QString("Channel %1").arg(index+1);
    if(key=="quality_pyramid"){
        const auto factor=value.toObject().value("factor").toInt();
        return factor>0?QString("Downsample x%1").arg(factor):QString("Scale %1").arg(index+1);
    }
    return analysis_review::item_name(key,value,index);
}
class Formatter {
    QStringList rows_;
    void row(const QString& name,const QString& value){rows_<<name+": "+value;}
    void heading(const QString& name){rows_<<name+":";}
    void object(const QJsonObject& data,const QString& group,int depth){
        if(depth>12)return;
        if(data.value("complete").isBool()&&!data.value("complete").toBool())
            row(group.isEmpty()?QString("Coverage"):group+" / Coverage","Incomplete");
        const auto keys=ordered(data);
        QStringList scalars,children,methods;
        for(const auto& key:keys){
            if(technical(key)||key=="complete"||(key=="index"&&!group.isEmpty())||
                (key=="factor"&&group.startsWith("Downsample x")))continue;
            const auto value=data.value(key);
            if(value.isNull()||value.isUndefined())continue;
            if(method(key))methods<<key;
            else if(value.isObject()||value.isArray())children<<key;
            else scalars<<key;
        }
        if(!scalars.isEmpty()){
            if(!group.isEmpty())heading(group);
            bool signal_heading=false;
            for(const auto& key:scalars){
                if(group=="Audio properties"&&!signal_heading&&
                    (key=="pcm_peak"||key=="pcm_rms"||key=="pcm_clipped_fraction"||key=="informative_fraction")){
                    heading("Signal level");signal_heading=true;
                }
                row(label(key),scalar(key,data.value(key)));
            }
        }
        for(const auto& key:children){
            const auto value=data.value(key);
            // Carry context when a subgroup would otherwise become ambiguous.
            const auto name=group.isEmpty()||group=="Channel analysis"||group=="Image quality metrics"?
                label(key):group+" / "+label(key);
            if(value.isObject())object(value.toObject(),name,depth+1);
            else array(key,value.toArray(),name,depth+1);
        }
        if(!methods.isEmpty()){
            heading(group.isEmpty()?QString("Analysis method"):group+" / Method");
            for(const auto& key:methods)row(label(key),scalar(key,data.value(key)));
        }
    }
    void array(const QString& key,const QJsonArray& values,const QString& group,int depth){
        if(depth>12||values.isEmpty())return;
        bool heading_written=false;
        for(qsizetype i=0;i<values.size();++i){
            const auto v=values.at(i);
            const auto name=item_label(key,v,i);
            if(v.isObject()){
                const auto title=(key=="channels"||key=="pages"||key=="frames"||key=="parts"||key=="quality_pyramid")&&depth<=2?
                    name:group+" / "+name;
                object(v.toObject(),title,depth+1);
            }else if(v.isArray()){
                if(key=="correlation"){
                    heading(name+" correlation");
                    const auto a=v.toArray();
                    for(qsizetype j=0;j<a.size();++j)row(QString("With channel %1").arg(j+1),scalar(key,a.at(j)));
                }else array(key,v.toArray(),group+" / "+name,depth+1);
            }else{
                if(!heading_written){heading(group);heading_written=true;}
                row(name,scalar(key,v));
            }
        }
    }
public:
    QString format(const QJsonObject& section){
        object(section,{},0);
        if(rows_.isEmpty())return "Analysis data: Available in full evidence";
        return rows_.join('\n');
    }
};
inline QString display(const QJsonObject& section){return Formatter().format(section);}
}
