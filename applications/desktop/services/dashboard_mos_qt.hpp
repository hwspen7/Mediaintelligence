#pragma once
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QFile>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QStringList>
#include <QSet>
#include <vector>
#include <optional>
#include <algorithm>
#include <cmath>
#include <limits>
namespace dashboard_mos_qt {
inline QStringList visual_names(){
    QStringList names{"log_pixels","clip","contrast","log_edge","blur","blur_support","noise","grid","ringing"};
    for(int i=0;i<6;++i)names<<"nss_"+QString::number(i);
    for(int scale:{2,4})for(const auto& name:QStringList{"blur","blur_support","noise","weak_grid","ringing","edge"})names<<"scale_"+QString::number(scale)+"_"+name;
    names<<QStringList{"p90_blur","p90_noise","p90_grid","regular_cadence","gap_fraction","hold_fraction","interval_jitter"};return names;
}
inline QStringList audio_names(){
    return {"log_rate","channels","log_seconds","rms","peak","clip","informative_fraction","mean_channel_rms","min_channel_rms","max_channel_peak","max_abs_dc","mean_difference_rms","max_channel_clip","mean_quiet_fraction","mean_block_range","cancellation_ratio","mean_abs_cross_correlation","spectral_centroid","spectral_spread","spectral_entropy","spectral_flux","peak_change_fraction","low_band_fraction","upper_band_fraction"};
}
inline double number(const QJsonValue& x){return x.isDouble()?x.toDouble():std::numeric_limits<double>::quiet_NaN();}
inline std::vector<double> array(const QJsonValue& x){
    std::vector<double> result;
    if(!x.isArray())return result;
    const auto a=x.toArray();if(a.size()>100000)return result;
    result.reserve(static_cast<std::size_t>(a.size()));for(const auto& v:a)result.push_back(number(v));return result;
}
inline bool finite(const std::vector<double>& a){return std::all_of(a.begin(),a.end(),[](double v){return std::isfinite(v);});}
struct Features{QString domain;std::vector<double> values;};
inline Features features(const QJsonObject& r,unsigned family){
    Features out;
    if(!r.value("review_only").toBool()||!r.value("complete").toBool())return out;
    if(family==2){out.domain="audio_general";out.values=array(r.value("mos_features"));}
    else{
        const auto w=r.value("width").toInteger(-1),h=r.value("height").toInteger(-1);
        if(w<32||h<32||w>8192||h>8192)return {};
        const auto q=family==0?r.value("quality").toObject():r;
        const auto p=q.value("perceptual").toObject();
        if(!(number(p.value("blur_support"))>=.002)||p.value("noise_samples").toInteger(-1)<64)return {};
        out.values={std::log(static_cast<double>(w*h)),number(q.value("clipped_fraction")),
            number(q.value(family==0?"luma_stddev":"mean_luma_stddev")),std::log1p(100*number(q.value("edge_energy"))),
            number(p.value("blur_reblur")),number(p.value("blur_support")),number(p.value("haar_noise_mad")),number(p.value("weak_grid")),number(p.value("ringing_proxy"))};
        const auto nss=array(r.value("natural_statistics"));if(nss.size()!=6)return {};
        out.values.insert(out.values.end(),nss.begin(),nss.end());
        const auto pyramid=r.value("quality_pyramid").toArray();if(pyramid.size()!=2)return {};
        for(int i=0;i<2;++i){
            const auto row=pyramid[i].toObject();const auto factor=2<<i;
            if(row.value("factor").toInt()!=factor||row.value("width").toInteger()!=(w+factor-1)/factor||row.value("height").toInteger()!=(h+factor-1)/factor)return {};
            for(const auto& name:QStringList{"blur","blur_support","noise","weak_grid","ringing","edge"}){
                const auto v=number(row.value(name));out.values.push_back(name=="edge"?std::log1p(100*v):v);
            }
        }
        if(family==0){
            out.domain="image";out.values.insert(out.values.end(),{number(p.value("blur_reblur")),number(p.value("haar_noise_mad")),number(p.value("weak_grid")),0.,0.,0.,0.});
        }else{
            if(r.value("quality_scope")!="all_decoded_visible_frames")return {};
            const auto cadence=r.value("frame_cadence").toObject(),temporal=r.value("temporal_quality").toObject();
            const auto n=r.value("sample_count").toInteger(-1),gaps=cadence.value("long_gap_candidates").toInteger(-1),holds=cadence.value("bracketed_hold_transitions").toInteger(-1);
            if(n<1||cadence.value("frames").toInteger()!=n||cadence.value("intervals").toInteger()!=n-1||!cadence.value("regular_cadence_supported").isBool()||gaps<0||holds<0||gaps>n-1||holds>n-1)return {};
            const double denom=static_cast<double>(std::max<qint64>(1,n-1));
            const auto interval=number(cadence.value("median_interval_ms")),jitter=number(cadence.value("jitter_mad_ms"));
            if(!std::isfinite(interval)||!std::isfinite(jitter)||interval<0||jitter<0)return {};
            out.values.insert(out.values.end(),{number(temporal.value("p90_blur")),number(temporal.value("p90_noise")),number(temporal.value("p90_weak_grid")),cadence.value("regular_cadence_supported").toBool()?1.:0.,
                static_cast<double>(gaps)/denom,static_cast<double>(holds)/denom,std::min(1.,jitter/std::max(1.,interval))});
            const auto profile=r.value("color_profile").toInt(-1);
            // Only the original calibration domains are supported. RGB16
            // professional routes must be independently qualified first.
            if(profile==0||profile==1)out.domain="video_sdr";else if(profile==2)out.domain="video_pq";else if(profile==3)out.domain="video_hlg";else return {};
        }
    }
    const auto expected=family==2?audio_names():visual_names();
    if(out.values.size()!=static_cast<std::size_t>(expected.size())||!finite(out.values)||std::any_of(out.values.begin(),out.values.end(),[](double v){return v<0||v>100;}))return {};
    return out;
}
struct Prediction{double score{},lower{},upper{};QString domain;};
class Model{
    QJsonObject model_;QString sha_;
public:
    bool load(const QString& path,const QString& sha,bool audio){
        model_={};sha_.clear();
        if(path.isEmpty()||sha.size()!=64||QFileInfo(path).isSymLink()||!QFileInfo(path).isFile())return false;
        QFile file(path);if(!file.open(QIODevice::ReadOnly)||file.size()<=0||file.size()>8*1024*1024)return false;
        const auto bytes=file.readAll();if(QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex())!=sha)return false;
        const auto m=QJsonDocument::fromJson(bytes).object();
        const auto expected=audio?audio_names():visual_names();QStringList names;
        for(const auto& value:m.value("features").toArray())names<<value.toString();
        if(m.value("schema").toInt()!=1||!m.value("qualified").toBool()||names!=expected||
            m.value("evidence_kind")!=(audio?"subjective_audio_corpus_user_attested":"subjective_corpus_user_attested")||
            m.value("domains").toObject().isEmpty())return false;
        model_=m;sha_=sha;return true;
    }
    QString digest()const{return sha_;}
    std::optional<Prediction> predict(const Features& f)const{
        if(f.domain.isEmpty()||f.values.empty()||model_.isEmpty())return {};
        const auto m=model_.value("domains").toObject().value(f.domain).toObject();const auto radius=number(m.value("radius"));
        if(!m.value("qualified").toBool()||!std::isfinite(radius)||radius<0||radius>20)return {};
        const auto stats=m.value("heldout_metrics").toObject();
        if(!(number(stats.value("coverage"))>=.9)||!(number(stats.value("srcc"))>=.8)||!(number(stats.value("plcc"))>=.8)||
            !(number(stats.value("mae"))<=10)||!(number(stats.value("interval_coverage"))>=.85))return {};
        QSet<QString> curve,interval;
        for(const auto& v:m.value("curve_content_groups").toArray())if(v.isString()&&!v.toString().isEmpty())curve.insert(v.toString());
        for(const auto& v:m.value("interval_content_groups").toArray())if(v.isString()&&!v.toString().isEmpty())interval.insert(v.toString());
        if(curve.size()<20||interval.size()<20||curve.intersects(interval))return {};
        const auto mu=array(m.value("mean")),scale=array(m.value("scale")),lo=array(m.value("support_low")),hi=array(m.value("support_high")),
            w=array(m.value("weights")),px=array(m.value("isotonic_x")),py=array(m.value("isotonic_y"));
        const auto n=f.values.size();
        if(mu.size()!=n||scale.size()!=n||lo.size()!=n||hi.size()!=n||w.size()!=1+2*n||px.size()<2||px.size()!=py.size()||
            !finite(mu)||!finite(scale)||!finite(lo)||!finite(hi)||!finite(w)||!finite(px)||!finite(py))return {};
        double raw=w[0];
        for(std::size_t i=0;i<n;++i){
            if(scale[i]<=0||lo[i]>hi[i]||f.values[i]<lo[i]||f.values[i]>hi[i])return {};
            const auto z=(f.values[i]-mu[i])/scale[i];raw+=z*w[1+i]+std::tanh(z)*w[1+n+i];
        }
        if(!std::isfinite(raw))return {};
        for(std::size_t i=0;i<px.size();++i)if(py[i]<0||py[i]>100||(i&&(px[i]<=px[i-1]||py[i]<py[i-1])))return {};
        double score=py.front();
        if(raw>=px.back())score=py.back();else if(raw>px.front()){
            const auto i=static_cast<std::size_t>(std::upper_bound(px.begin(),px.end(),raw)-px.begin());
            score=py[i-1]+(raw-px[i-1])*(py[i]-py[i-1])/(px[i]-px[i-1]);
        }
        return Prediction{score,std::max(0.,score-radius),std::min(100.,score+radius),f.domain};
    }
};
}
