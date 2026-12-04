#pragma once
#include "../analysis_review.hpp"
#include <QHash>
#include <QLocale>
#include <cmath>

namespace library_report_format {
// A presentation allowlist, not a generic JSON renderer. Unknown fields,
// transport details and implementation flags remain in the original evidence.
inline QString number(double v,int digits=6){
    if(!std::isfinite(v))return {};
    if(v==0)return "0";
    if(std::floor(v)==v&&std::abs(v)<=9007199254740991.)
        return QLocale(QLocale::English,QLocale::UnitedStates).toString(static_cast<qint64>(v));
    return QString::number(v,'g',digits);
}
inline QString scalar(const QString& key,const QJsonValue& value){
    if(!value.isDouble())return {};
    const double n=value.toDouble();
    if(!std::isfinite(n))return {};
    if(key=="rate"&&n>0)return number(n/1000.,7)+" kHz";
    if(key=="decoded_seconds"||key=="duration_estimate_seconds")return QString::number(n,'f',2)+" s";
    if(key=="container_bitrate_estimate_bps")return number(n/1000.)+" kb/s";
    if(key=="width"||key=="height")return QString::number(n,'f',0)+" px";
    if(key=="bits"||key=="sample_bits")return number(n)+" bit";
    if(key=="nominal_fps")return number(n)+" fps";
    if(key=="psnr_db")return number(n)+" dB";
    if(key.endsWith("_ms"))return number(n)+" ms";
    if((key.endsWith("_fraction")||key=="mean_alpha")&&n>=0&&n<=1)return number(n*100.,5)+"%";
    return number(n);
}
inline QString sample_encoding(int code){
    switch(code){
    case 1:return "Unsigned integer";
    case 2:return "Signed integer";
    case 3:return "Floating point";
    default:return {};
    }
}
inline QString color_space(const QString& domain){
    if(domain.startsWith("icc_srgb"))return "ICC to sRGB";
    if(domain.startsWith("exif_srgb"))return "EXIF sRGB";
    if(domain.startsWith("assumed_srgb"))return "Assumed sRGB";
    if(domain.startsWith("nclx_sdr"))return "NCLX SDR";
    if(domain.startsWith("nclx_pq"))return "NCLX PQ (HDR)";
    if(domain.startsWith("nclx_hlg"))return "NCLX HLG (HDR)";
    if(domain=="rgba16_color_review")return "Per-frame RGBA";
    if(domain=="native_exr_structured")return "Native OpenEXR";
    return {};
}
struct Field {const char* key;const char* label;};
class Formatter {
    QStringList rows_;
    void row(const QString& name,const QString& value){
        if(!name.isEmpty()&&!value.isEmpty())rows_<<name+": "+value;
    }
    void field(const QJsonObject& data,const Field& f){
        row(f.label,scalar(f.key,data.value(f.key)));
    }
    void fields(const QJsonObject& data,std::initializer_list<Field> list){
        for(const auto& f:list)field(data,f);
    }
    template<class F> void group(const QString& title,F body){
        const auto start=rows_.size();body();
        if(rows_.size()>start)rows_.insert(start,title+":");
    }
    void dimensions(const QJsonObject& data){
        const auto w=data.value("width"),h=data.value("height");
        if(w.isDouble()&&h.isDouble()&&w.toDouble()>0&&h.toDouble()>0)
            row("Resolution",QString::number(w.toInteger())+" x "+QString::number(h.toInteger())+" px");
    }
    void image_metrics(const QJsonObject& data){
        group("Exposure and contrast",[&]{
            fields(data,{{"mean_luma","Mean luminance"},{"luma_stddev","Luminance deviation"},
                {"mean_luma_stddev","Mean luminance deviation"},{"clipped_fraction","Clipped pixels"}});
        });
        group("Detail and artifacts",[&]{
            fields(data,{{"laplacian_energy","Laplacian energy"},{"edge_energy","Edge energy"},
                {"flat_noise_proxy","Flat-region noise estimate"},{"block_ratio_proxy","Blocking ratio estimate"}});
            const auto p=data.value("perceptual").toObject();
            fields(p,{{"blur_reblur","Blur estimate"},{"haar_noise_mad","Noise estimate (MAD)"},
                {"weak_grid","Weak grid indicator"},{"ringing_proxy","Ringing estimate"}});
        });
    }
    void image(const QJsonObject& e){
        dimensions(e);
        const auto q=e.value("quality").toObject();
        image_metrics(q.isEmpty()?e:q);
        const auto frames=e.value("frames").toArray();
        if(!frames.isEmpty()){
            row("Sequence frames",number(frames.size()));
            // Representative first frame only; never label it a sequence average.
            const auto first=frames.first().toObject();
            group("First frame / page",[&]{dimensions(first);
                const auto white=first.value("white_background").toObject();
                group("White background",[&]{image_metrics(white);});
            });
        }
        const auto projections=e.value("visual_projections").toArray();
        if(!projections.isEmpty()){
            row("Visual projections",number(projections.size()));
            const auto first=projections.first().toObject();
            group("First visual projection",[&]{dimensions(first);image_metrics(first.value("quality").toObject());});
        }
        if(e.value("visual_projection_complete").isBool()&&!e.value("visual_projection_complete").toBool())
            row("Visual quality","Unavailable");
    }
    void video(const QJsonObject& e,bool timing){
        dimensions(e);
        fields(e,{{"duration_estimate_seconds","Estimated duration"},{"container_bitrate_estimate_bps","Estimated container bitrate"},
            {"sample_count","Analyzed frames"}});
        const auto cadence=e.value("frame_cadence").toObject();
        const auto temporal=e.value("temporal_quality").toObject();
        if(!timing)image_metrics(e);
        group("Temporal analysis",[&]{
            fields(temporal,{{"sample_period_ms","Sampling interval"},{"scene_cut_candidates","Scene cut candidates"},
                {"flash_candidates","Flash candidates"},{"near_identical_sample_transitions","Near-identical transitions"},
                {"longest_repeat_run_transitions","Longest repeat run (transitions)"}});
        });
        group("Frame timing",[&]{
            // A nominal rate is meaningful only when regular cadence is supported.
            if(cadence.value("regular_cadence_supported").toBool())
                field(cadence,{"nominal_fps","Nominal frame rate"});
            fields(cadence,{{"median_interval_ms","Median frame interval"},{"max_interval_ms","Maximum frame interval"},
                {"jitter_mad_ms","Timing jitter (MAD)"},{"long_gap_candidates","Long gap candidates"}});
        });
        const auto scope=e.value("quality_scope").toString();
        if(scope=="sampled_full_visible_frames")row("Coverage","Sampled frames");
        else if(scope=="all_decoded_visible_frames")row("Coverage","All decoded visible frames");
    }
    void audio(const QJsonObject& e){
        const auto a=e.value("audio").toObject();
        group("Audio properties",[&]{
            fields(a,{{"decoded_seconds","Duration"},{"rate","Sample rate"},{"channels","Channels"}});
        });
        group("Signal level",[&]{
            fields(a,{{"pcm_peak","Peak amplitude"},{"pcm_rms","RMS amplitude"},{"rms","RMS amplitude"},
                {"pcm_clipped_fraction","Clipped samples"},{"informative_fraction","Informative audio"}});
        });
        const auto cq=e.value("channel_quality").toObject();
        const auto channels=cq.value("channels").toArray();
        for(qsizetype i=0;i<channels.size();++i){
            const auto c=channels[i].toObject();
            group(QString("Channel %1").arg(i+1),[&]{
                fields(c,{{"peak","Peak amplitude"},{"rms","RMS amplitude"},{"clipped_fraction","Clipped samples"},
                    {"quiet_fraction","Quiet samples"},{"crest_factor","Crest factor"},{"dc","DC offset"}});
            });
        }
        if(channels.size()>1){
            group("Channel balance",[&]{
                fields(cq,{{"cancellation_ratio","Cancellation ratio"}});
                const auto correlations=cq.value("correlation").toArray();
                // Show each unique cross-channel pair once, not the symmetric matrix or self-correlations.
                for(qsizetype i=0;i<correlations.size();++i){
                    const auto r=correlations[i].toArray();
                    for(qsizetype j=i+1;j<r.size()&&j<channels.size();++j)
                        row(QString("Channels %1 / %2 correlation").arg(i+1).arg(j+1),scalar("correlation",r[j]));
                }
            });
        }
    }
    void sample_statistics(const QJsonObject& data){
        fields(data,{{"min","Minimum"},{"max","Maximum"},{"mean","Mean"},{"variance","Variance"},
            {"finite","Finite samples"}});
        // Exceptions are useful findings; zero-count implementation details are not.
        for(const Field& f:std::initializer_list<Field>{{"nonfinite","Non-finite samples"},{"nan","NaN samples"},
            {"positive_infinity","Positive infinities"},{"negative_infinity","Negative infinities"}})
            if(data.value(f.key).toDouble()>0)field(data,f);
    }
    void precision(const QJsonObject& e){
        const auto pages=e.value("native_precision").toObject().value("pages").toArray();
        if(!pages.isEmpty())row("Native pages",number(pages.size()));
        for(qsizetype i=0;i<pages.size();++i){
            const auto p=pages[i].toObject();
            group(QString("Page %1").arg(i+1),[&]{
                dimensions(p);
                fields(p,{{"bits","Sample depth"},{"channels","Channels"}});
                row("Sample encoding",sample_encoding(p.value("sample_format").toInt(-1)));
            });
            const auto stats=p.value("statistics").toArray();
            for(qsizetype j=0;j<stats.size();++j)
                group(QString("Page %1 / Channel %2").arg(i+1).arg(j+1),[&]{sample_statistics(stats[j].toObject());});
        }
        const auto exr=e.value("channels").toArray();
        for(qsizetype i=0;i<exr.size();++i){
            const auto c=exr[i].toObject();
            const auto hex=c.value("name_hex").toString().toLatin1();
            const auto name=QString::fromUtf8(QByteArray::fromHex(hex)).simplified();
            const auto part=c.value("part").toInteger();
            const auto level_x=c.value("level_x").toInteger(),level_y=c.value("level_y").toInteger();
            const auto channel=name.isEmpty()?QString("Channel %1").arg(i+1):name;
            group(QString("Part %1 / Level %2,%3 / %4").arg(part).arg(level_x).arg(level_y).arg(channel),
                [&]{fields(c,{{"samples","Samples"}});sample_statistics(c);});
        }
    }
    void color(const QJsonObject& e){
        row("Color representation",color_space(e.value("sample_domain").toString()));
        const auto a=e.value("alpha_evidence").toObject();
        const auto pixels=a.value("pixels").toDouble();
        if(pixels>0){
            group("Transparency",[&]{
                for(const Field& f:std::initializer_list<Field>{{"transparent","Transparent pixels"},
                    {"partial","Partially transparent"},{"opaque","Opaque pixels"}}){
                    const auto v=a.value(f.key);
                    if(v.isDouble()&&v.toDouble()>=0&&v.toDouble()<=pixels)
                        row(f.label,number(v.toDouble()/pixels*100.,5)+"%");
                }
                if(a.value("mean").isDouble())row("Mean opacity",scalar("mean_alpha",a.value("mean")));
            });
        }
        const auto frames=e.value("frames").toArray();
        for(qsizetype i=0;i<frames.size();++i){
            const auto frame=frames[i].toObject();
            group(QString("Frame / page %1").arg(i+1),[&]{
                const auto code=frame.value("color_domain").toInt(-1);
                if(code>=0&&code<=6)row("Color representation",analysis_review::color_domain(code));
                fields(frame,{{"mean_alpha","Mean opacity"},{"transparent_fraction","Transparent pixels"}});
            });
        }
        const auto parts=e.value("parts").toArray();
        for(qsizetype i=0;i<parts.size();++i){
            const auto p=parts[i].toObject();
            const auto c=p.value("chromaticities").toArray();
            if(c.size()!=8)continue;
            group(QString("Part %1 chromaticities").arg(p.value("part").toInteger(i)),[&]{
                const QStringList names{"Red x / y","Green x / y","Blue x / y","White x / y"};
                for(int j=0;j<4;++j)if(c[j*2].isDouble()&&c[j*2+1].isDouble())
                    row(names[j],number(c[j*2].toDouble())+" / "+number(c[j*2+1].toDouble()));
            });
        }
    }
public:
    QString format(const QJsonObject& e,const QString& kind){
        if(e.value("complete").isBool()&&!e.value("complete").toBool())row("Analysis","Incomplete");
        if(kind=="image")image(e);
        else if(kind=="video"||kind=="video-dense")video(e,kind=="video-dense");
        else if(kind=="audio")audio(e);
        else if(kind=="precision")precision(e);
        else if(kind=="color")color(e);
        if(rows_.isEmpty())return "Measurements: Unavailable";
        return rows_.join('\n');
    }
};
inline QString display(const QJsonObject& section,const QString& kind){return Formatter().format(section,kind);}
}
