#pragma once
#include <QtWidgets>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QRegularExpression>
#include <QFile>
#include <QFileInfo>
#include <cmath>
namespace analysis_review {
inline bool digest(const QString& v){return QRegularExpression("^[0-9a-f]{64}$").match(v).hasMatch();}
inline QString label(QString key){
    if(key=="native_precision")return "Native samples";
    if(key=="alpha_evidence")return "Alpha";
    if(key=="sample_domain")return "Sample domain";
    if(key=="source_sha256")return "Source SHA-256";
    if(key=="quality_precision")return "Analysis precision";
    if(key=="mean_luma")return "Mean luma";
    if(key=="name_hex")return "Channel name (hex)";
    if(key=="native_layout_sha256")return "Native layout SHA-256";
    if(key=="mse")return "MSE";
    if(key=="ssim")return "SSIM";
    if(key=="psnr_db")return "PSNR (dB)";
    key.replace('_',' ');
    if(!key.isEmpty())key[0]=key[0].toUpper();
    return key;
}
inline QString value(const QJsonValue& v){
    if(v.isNull()||v.isUndefined())return "Unavailable";
    if(v.isBool())return v.toBool()?"Yes":"No";
    if(v.isDouble()){
        const auto d=v.toDouble();
        return std::isfinite(d)?QString::number(d,'g',17):QString("Unavailable");
    }
    return v.toString();
}
inline QString color_domain(int v){
    switch(v){
    case 0:return "Native / unmanaged";
    case 1:return "Assumed sRGB";
    case 2:return "ICC to sRGB";
    case 3:return "NCLX SDR";
    case 4:return "NCLX PQ";
    case 5:return "NCLX HLG";
    case 6:return "EXIF sRGB";
    default:return "Unknown";
    }
}
inline bool accepted(const QJsonObject& e,const QString& sha){
    return digest(sha)&&e.value("source_sha256").toString()==sha&&
        e.value("review_only").isBool()&&e.value("review_only").toBool()&&
        e.value("complete").isBool()&&!e.value("mutation_authorized").toBool(true);
}
inline bool native_available(const QJsonObject& e){
    if(!accepted(e,e.value("source_sha256").toString()))return false;
    const auto n=e.value("native_precision").toObject();
    if(n.value("complete").toBool()&&!n.value("pages").toArray().isEmpty())return true;
    return e.value("quality_scope").toString()=="all_exr_parts_levels_channels"&&
        e.value("complete").toBool()&&digest(e.value("native_layout_sha256").toString())&&
        !e.value("channels").toArray().isEmpty();
}
inline bool color_available(const QJsonObject& e){
    if(!accepted(e,e.value("source_sha256").toString()))return false;
    const auto domain=e.value("sample_domain").toString();
    if(e.value("visual_projection_complete").toBool()&&
        (domain.startsWith("icc_")||domain.startsWith("nclx_")||domain.startsWith("exif_")||domain.startsWith("assumed_srgb")))return true;
    if(e.value("alpha_evidence").toObject().value("pixels").toDouble()>0)return true;
    const auto frames=e.value("frames").toArray();
    if(e.value("color_policy").toString()=="per_frame"&&!frames.isEmpty()){
        for(const auto& frame:frames){
            const auto color=frame.toObject().value("color_domain").toInt(-1);
            if(color<1||color>6)return false;
        }
        return true;
    }
    for(const auto& part:e.value("parts").toArray())
        if(part.toObject().value("chromaticities").toArray().size()==8)return true;
    return false;
}
inline bool archive_category(const QString& v){return v=="exact"||v=="near";}
inline QString item_name(const QString& key,const QJsonValue& v,qsizetype i){
    const auto o=v.toObject();
    if(key=="frames")return QString("Frame / page %1").arg(o.value("index").toInteger(i)+1);
    if(key=="correlation")return QString("Channel %1").arg(i+1);
    if(key=="pages")return QString("Page %1").arg(o.value("index").toInteger(i)+1);
    if(key=="parts"||key=="visual_projections")return QString("Part %1").arg(o.value("part").toInteger(i));
    if(key=="channels"||key=="statistics")return QString("Channel %1").arg(o.value("index").toInteger(i)+1);
    if(key=="quality_pyramid")return QString("Scale %1").arg(o.value("factor").toInt());
    if(key=="natural_statistics"&&i<6){
        static const QStringList names{"32 × 32 normalized variance / 8","32 × 32 normalized fourth moment / 32","32 × 32 adjacent correlation (mapped)","16 × 16 normalized variance / 8","16 × 16 normalized fourth moment / 32","16 × 16 adjacent correlation (mapped)"};
        return names[i];
    }
    if(key=="chromaticities"&&i<8){
        static const QStringList names{"Red x","Red y","Green x","Green y","Blue x","Blue y","White x","White y"};
        return names[i];
    }
    return QString("Component %1").arg(i+1);
}
inline void append(QTreeWidgetItem* parent,const QString& key,const QJsonValue& v,int& budget,int depth=0){
    if(budget<=0||depth>16)return;
    --budget;
    auto* row=new QTreeWidgetItem(parent);
    row->setText(0,label(key));
    if(v.isObject()){
        const auto o=v.toObject();
        for(auto it=o.begin();it!=o.end()&&budget>0;++it)append(row,it.key(),it.value(),budget,depth+1);
    }else if(v.isArray()){
        const auto a=v.toArray();row->setText(1,QString("%1 entries").arg(a.size()));
        for(qsizetype i=0;i<a.size()&&budget>0;++i)append(row,item_name(key,a[i],i),a[i],budget,depth+1);
    }else if(key=="color_domain"&&v.isDouble()){
        row->setText(1,color_domain(v.toInt(-1)));
    }else row->setText(1,value(v));
}
inline void add_tab(QTabWidget* tabs,const QString& name,const QJsonObject& data){
    if(data.isEmpty())return;
    auto* tree=new QTreeWidget;
    tree->setColumnCount(2);tree->setHeaderLabels({"Property","Value"});
    tree->setAlternatingRowColors(true);tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    tree->header()->setSectionResizeMode(0,QHeaderView::ResizeToContents);
    tree->header()->setSectionResizeMode(1,QHeaderView::Stretch);
    int budget=40000;
    for(auto it=data.begin();it!=data.end()&&budget>0;++it)append(tree->invisibleRootItem(),it.key(),it.value(),budget);
    if(budget<=0)new QTreeWidgetItem(tree,{"Display limit reached","Export full evidence for remaining entries"});
    tree->expandToDepth(0);tabs->addTab(tree,name);
}
inline void show(QWidget* parent,const QString& title,const QJsonObject& e){
    QDialog dialog(parent);dialog.setWindowTitle(title);dialog.resize(960,650);
    auto* layout=new QVBoxLayout(&dialog);
    if(e.contains("complete")&&!e.value("complete").toBool())
        layout->addWidget(new QLabel("Incomplete analysis — available evidence only"));
    auto* tabs=new QTabWidget;layout->addWidget(tabs,1);
    QJsonObject remaining=e;
    const auto tab=[&](const QString& name,const QStringList& keys){
        QJsonObject data;
        for(const auto& k:keys)if(remaining.contains(k))data.insert(k,remaining.take(k));
        add_tab(tabs,name,data);
    };
    tab("Overview",{"source_sha256","left_sha256","right_sha256","complete","quality_scope","scope","width","height","sample_count","sampled_pixels","review_only","mutation_authorized","kind","score"});
    tab("Quality",{"quality","quality_pyramid","perceptual","natural_statistics","mean_luma","luma_stddev","mse","ssim","psnr_db","ms_ssim","gms_mean","gmsd_valid_interior"});
    tab("Native",{"native_precision","native_layout_sha256","chunks","records","channels"});
    tab("Color",{"sample_domain","quality_sample_domain","visual_sample_domain","color_managed","color_policy","color_profile","quality_precision","alpha_evidence","visual_projection_complete","visual_projection_error"});
    tab("Frames / parts",{"frames","parts","visual_projections","temporal_quality","frame_cadence"});
    tab("Audio",{"audio","channel_quality"});
    tab("Matches",{"sequence","still_sequence","exr","video","catalog_left","catalog_right","visual","cnn"});
    add_tab(tabs,"Additional evidence",remaining);
    auto* buttons=new QDialogButtonBox(QDialogButtonBox::Close);
    auto* save=buttons->addButton("Export evidence",QDialogButtonBox::ActionRole);
    QObject::connect(save,&QPushButton::clicked,&dialog,[&]{
        const auto dest=QFileDialog::getSaveFileName(&dialog,"Export analysis evidence",{},"JSON (*.json)");
        if(dest.isEmpty()||QFileInfo::exists(dest))return;
        QFile file(dest);const auto raw=QJsonDocument(e).toJson(QJsonDocument::Indented);
        if(!file.open(QIODevice::WriteOnly|QIODevice::NewOnly)||file.write(raw)!=raw.size())
            QMessageBox::warning(&dialog,"Export","Unable to export evidence");
    });
    QObject::connect(buttons,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
    layout->addWidget(buttons);dialog.exec();
}
}
