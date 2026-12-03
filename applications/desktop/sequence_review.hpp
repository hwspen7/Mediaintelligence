#pragma once
#include <QtWidgets>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <cmath>
#include "analysis_review.hpp"

namespace sequence_review {
struct Evidence {
    QList<QJsonObject> frames;
    QJsonObject footer;
};
inline bool digest(const QString& s){return QRegularExpression("^[0-9a-f]{64}$").match(s).hasMatch();}
inline bool unit(QJsonValue v){const auto x=v.toDouble(-1.);return v.isDouble()&&std::isfinite(x)&&x>=0&&x<=1;}
inline bool parse(const QByteArray& data,const QString& source,const QString& model,
    const QString& reference,Evidence& out){
    if(data.isEmpty()||data.size()>16*1024*1024||!digest(source)||
        (!model.isEmpty()&&!digest(model))||(!reference.isEmpty()&&!digest(reference)))return false;
    Evidence candidate;
    for(const auto& line:data.split('\n')){
        if(line.trimmed().isEmpty())continue;
        QJsonParseError err{};const auto doc=QJsonDocument::fromJson(line,&err);
        if(err.error!=QJsonParseError::NoError||!doc.isObject()||!candidate.footer.isEmpty())return false;
        const auto row=doc.object();
        if(row.value("schema").toInt()!=1)return false;
        if(row.value("kind").toString()=="footer"){
            candidate.footer=row;
            continue;
        }
        if(row.value("kind").toString()!="frame"||row.value("index").toInteger(-1)!=candidate.frames.size()||
            candidate.frames.size()>=4096||row.value("width").toInt()<=0||row.value("height").toInt()<=0||
            row.value("width").toInt()>8192||row.value("height").toInt()>8192||
            !digest(row.value("rgba16le_sha256").toString())||!unit(row.value("mean_alpha")))return false;
        if(!row.value("duration").isNull()){
            const auto duration=row.value("duration").toObject();
            const auto n=duration.value("numerator").toInteger(-1),d=duration.value("denominator").toInteger(-1);
            if(n<0||d<=0||n>0xffffffffll||d>0xffffffffll)return false;
        }
        if(!model.isEmpty()){
            if(!digest(row.value("embedding_sha256").toString()))return false;
            const auto previous=row.value("previous_cosine");
            if(candidate.frames.isEmpty()){if(!previous.isNull())return false;}
            else if(!previous.isDouble()||!std::isfinite(previous.toDouble())||previous.toDouble()<-1.000001||previous.toDouble()>1.000001)return false;
        }else{
            if(!unit(row.value("transparent_fraction")))return false;
            for(const auto& key:{"black_background","white_background"}){
                const auto q=row.value(key).toObject();
                if(!unit(q.value("mean_luma"))||!unit(q.value("clipped_fraction")))return false;
            }
        }
        candidate.frames.push_back(row);
    }
    const auto& f=candidate.footer;
    const bool managed=f.value("color_policy").toString()=="per_frame";
    if(managed){
        for(const auto& frame:candidate.frames){const auto v=frame.value("color_domain");
            if(!v.isDouble()||v.toInt(-1)<1||v.toInt(-1)>6||v.toDouble()!=v.toInt())return false;}
    }
    if(candidate.frames.isEmpty()||f.value("frames").toInteger(-1)!=candidate.frames.size()||
        !f.value("complete").toBool()||!f.value("review_only").toBool()||(!managed&&f.value("color_managed").toBool(true))||
        f.value("source_sha256").toString()!=source)return false;
    if(!model.isEmpty()){
        if(f.value("model_sha256").toString()!=model||f.value("mutation_authorized").toBool(true)||
            f.value("embedding_dimensions").toInt()<=0||f.value("preprocessing").toString().isEmpty())return false;
        if(!reference.isEmpty()){
            const auto comparison=f.value("comparison").toObject();
            if(comparison.value("source_sha256").toString()!=reference||comparison.value("frames").toInt()<=0||
                !unit(comparison.value("semantic_similarity"))||!unit(comparison.value("visual_similarity"))||
                !unit(comparison.value("coverage"))||!comparison.value("comparable").isBool())return false;
        }else if(f.contains("comparison"))return false;
    }
    out=std::move(candidate);return true;
}
inline QString decimal(QJsonValue v){return v.isDouble()?QString::number(v.toDouble(),'f',4):QString("-");}
inline void show(QWidget* parent,const Evidence& e,bool semantic){
    QDialog dialog(parent);dialog.setWindowTitle(semantic?"Sequence semantic analysis":"Sequence quality analysis");
    dialog.resize(930,530);
    auto* layout=new QVBoxLayout(&dialog);
    auto* summary=new QLabel(QString("%1 frames / pages").arg(e.frames.size()));
    const auto c=e.footer.value("comparison").toObject();
    if(!c.isEmpty()){
        if(c.value("comparable").toBool())
            summary->setText(summary->text()+QString("    Semantic similarity: %1    Visual similarity: %2    Coverage: %3")
                .arg(decimal(c.value("semantic_similarity")),decimal(c.value("visual_similarity")),decimal(c.value("coverage"))));
        else summary->setText(summary->text()+"    Incompatible sequence types");
    }
    summary->setTextInteractionFlags(Qt::TextSelectableByMouse);layout->addWidget(summary);
    auto* table=new QTableWidget(static_cast<int>(e.frames.size()),semantic?7:8);
    table->setHorizontalHeaderLabels(semantic?QStringList{"Frame","Size","Duration","Alpha","Color","Previous cosine","Embedding SHA-256"}:
        QStringList{"Frame","Size","Duration","Alpha","Transparent","Black luma","White luma","RGBA SHA-256"});
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);table->setAlternatingRowColors(true);
    table->verticalHeader()->hide();
    for(int i=0;i<e.frames.size();++i){
        const auto& f=e.frames[i];const auto duration=f.value("duration").toObject();
        QStringList cells{QString::number(i+1),
            QString("%1 x %2").arg(f.value("width").toInt()).arg(f.value("height").toInt()),
            duration.isEmpty()?QString("-"):QString::number(duration.value("numerator").toDouble()/duration.value("denominator").toDouble(),'f',4)+" s",
            decimal(f.value("mean_alpha"))};
        if(semantic)cells<<(f.contains("color_domain")?analysis_review::color_domain(f.value("color_domain").toInt(-1)):QString("Not reported"))<<decimal(f.value("previous_cosine"))<<f.value("embedding_sha256").toString();
        else cells<<decimal(f.value("transparent_fraction"))<<decimal(f.value("black_background").toObject().value("mean_luma"))
            <<decimal(f.value("white_background").toObject().value("mean_luma"))<<f.value("rgba16le_sha256").toString();
        for(int col=0;col<cells.size();++col)table->setItem(i,col,new QTableWidgetItem(cells[col]));
    }
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    table->horizontalHeader()->setStretchLastSection(true);layout->addWidget(table);
    auto* note=new QLabel(e.footer.value("color_policy").toString()=="per_frame"?"Read-only. Per-frame color policy.":"Read-only. Native sample-space projection.");
    layout->addWidget(note);
    auto* close=new QDialogButtonBox(QDialogButtonBox::Close);
    QObject::connect(close,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);layout->addWidget(close);
    dialog.exec();
}
}
