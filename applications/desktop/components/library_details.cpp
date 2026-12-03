#include "library_details.hpp"
#include "library_thumbnails.hpp"
#include "icons.hpp"
#include "../views/library.hpp"
#include <QtWidgets>
#include <QTextOption>
#include <QTextDocument>
#include <QFileInfo>
#include <QDateTime>
#include <QDir>
#include <QLocale>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <utility>

namespace {
constexpr qsizetype result_limit=1024*1024;
QString title_for(const QString& key){
    if(key=="image")return "Image quality";
    if(key=="video")return "Video quality";
    if(key=="video-dense")return "Dense video analysis";
    if(key=="audio")return "Audio quality";
    if(key=="heatmaps")return "Evidence heatmaps";
    return "Properties";
}
}

LibraryDetails::LibraryDetails(QWidget* parent):QFrame(parent){
    setObjectName("libraryDetails");
    setFixedWidth(300);
    setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Expanding);
    auto* outer=new QVBoxLayout(this);
    outer->setContentsMargins(12,10,12,10);
    outer->setSpacing(8);
    auto* header=new QHBoxLayout;
    auto* title=new QLabel("Details");
    title->setObjectName("sectionTitle");
    header->addWidget(title);header->addStretch();
    auto* close=new QPushButton(QString::fromUtf8("\xC3\x97"));
    close->setObjectName("libraryDetailsClose");close->setAccessibleName("Close details");close->setFixedSize(26,26);
    header->addWidget(close);outer->addLayout(header);
    preview_=new QLabel;
    preview_->setObjectName("libraryPreview");preview_->setAlignment(Qt::AlignCenter);
    preview_->setFixedHeight(144);preview_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    preview_->setMinimumWidth(0);preview_->setWordWrap(true);
    outer->addWidget(preview_);
    const auto wrapped=[](const QString& key,int height){
        auto* edit=new QTextEdit;
        edit->setObjectName(key);edit->setReadOnly(true);edit->setAcceptRichText(false);
        edit->setFrameShape(QFrame::NoFrame);edit->setLineWrapMode(QTextEdit::WidgetWidth);
        edit->setWordWrapMode(QTextOption::WrapAnywhere);
        edit->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);edit->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        edit->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);edit->document()->setDocumentMargin(0);
        edit->setFixedHeight(height);return edit;
    };
    name_=wrapped("libraryDetailName",40);
    auto name_font=name_->font();name_font.setBold(true);name_->setFont(name_font);outer->addWidget(name_);
    page_title_=new QLabel("Properties");page_title_->setObjectName("sectionTitle");outer->addWidget(page_title_);
    pages_=new QStackedWidget;pages_->setObjectName("libraryDetailPages");pages_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);
    auto* properties=new QWidget;auto* column=new QVBoxLayout(properties);column->setContentsMargins(0,0,0,0);column->setSpacing(5);
    auto* form=new QFormLayout;form->setContentsMargins(0,0,0,0);form->setHorizontalSpacing(12);form->setVerticalSpacing(5);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    const auto field=[form](const QString& label){
        auto* value=new QLabel;value->setTextFormat(Qt::PlainText);value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        value->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);form->addRow(label,value);return value;
    };
    type_=field("Type");size_=field("Size");modified_=field("Modified");column->addLayout(form);
    column->addWidget(new QLabel("Location"));path_=wrapped("libraryDetailPath",54);column->addWidget(path_);column->addStretch();
    pages_->addWidget(properties);
    auto* analysis=new QWidget;auto* analysis_layout=new QVBoxLayout(analysis);analysis_layout->setContentsMargins(0,0,0,0);analysis_layout->setSpacing(6);
    analysis_scope_=new QLabel;analysis_scope_->setObjectName("libraryAnalysisScope");analysis_scope_->setWordWrap(true);analysis_scope_->setTextFormat(Qt::PlainText);
    analysis_scope_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);analysis_layout->addWidget(analysis_scope_);
    metrics_=new QLabel;metrics_->setObjectName("libraryAnalysisMetrics");metrics_->setTextFormat(Qt::PlainText);metrics_->setWordWrap(true);
    metrics_->setAlignment(Qt::AlignTop|Qt::AlignLeft);metrics_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    metrics_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);analysis_layout->addWidget(metrics_,1);
    advanced_=new QPushButton("Open evidence");advanced_->setObjectName("libraryAnalyzeAdvanced");analysis_layout->addWidget(advanced_);
    report_=new QPushButton("Full report");report_->setObjectName("libraryFullReport");analysis_layout->addWidget(report_);
    pages_->addWidget(analysis);outer->addWidget(pages_,1);
    auto* footer=new QHBoxLayout;footer->setSpacing(8);
    previous_=new QPushButton;previous_->setObjectName("libraryDetailPrevious");previous_->setText(QString::fromUtf8("\xE2\x80\xB9"));previous_->setAccessibleName("Previous analysis page");previous_->setFixedSize(34,28);
    next_=new QPushButton;next_->setObjectName("libraryDetailNext");next_->setText(QString::fromUtf8("\xE2\x80\xBA"));next_->setAccessibleName("Next analysis page");next_->setFixedSize(34,28);
    page_number_=new QLabel;page_number_->setObjectName("libraryDetailPageNumber");page_number_->setAlignment(Qt::AlignCenter);
    footer->addWidget(previous_);footer->addWidget(page_number_,1);footer->addWidget(next_);outer->addLayout(footer);
    connect(previous_,&QPushButton::clicked,this,[this]{show_page(page_number_->property("index").toInt()-1);});
    connect(next_,&QPushButton::clicked,this,[this]{show_page(page_number_->property("index").toInt()+1);});
    connect(close,&QPushButton::clicked,this,[this]{clear();});
    connect(advanced_,&QPushButton::clicked,this,[this]{if(analysis_action_&&!selected_.isEmpty())analysis_action_(selected_,"heatmaps");});
    connect(report_,&QPushButton::clicked,this,[this]{
        const auto report=results_.value(page_keys_.value(page_number_->property("index").toInt())).report;
        if(report.isEmpty())return;
        QDialog dialog(this);dialog.setWindowTitle("Analysis report");dialog.resize(660,520);
        auto* layout=new QVBoxLayout(&dialog);auto* text=new QPlainTextEdit;
        text->setReadOnly(true);text->setPlainText(report);layout->addWidget(text);
        auto* close_button=new QDialogButtonBox(QDialogButtonBox::Close);
        connect(close_button,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);layout->addWidget(close_button);dialog.exec();
    });
    debounce_.setSingleShot(true);debounce_.setInterval(100);
    deadline_.setSingleShot(true);deadline_.setInterval(26000);
    connect(&debounce_,&QTimer::timeout,this,[this]{request_preview();});
    connect(&deadline_,&QTimer::timeout,this,[this]{overflow_=true;process_.kill();});
    connect(&process_,&QProcess::readyReadStandardOutput,this,[this]{
        const auto bytes=process_.readAllStandardOutput();
        if(output_.size()+bytes.size()>result_limit){overflow_=true;process_.kill();return;}output_+=bytes;
    });
    connect(&process_,&QProcess::readyReadStandardError,this,[this]{process_.readAllStandardError();});
    connect(&process_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart)finish_preview(-1,QProcess::CrashExit);
    });
    connect(&process_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus status){finish_preview(code,status);});
    analysis_debounce_.setSingleShot(true);analysis_debounce_.setInterval(450);
    connect(&analysis_debounce_,&QTimer::timeout,this,[this]{schedule_analysis();});
    connect(&analysis_process_,&QProcess::readyReadStandardOutput,this,[this]{
        const auto bytes=analysis_process_.readAllStandardOutput();
        if(analysis_output_.size()+bytes.size()>result_limit){analysis_overflow_=true;return;}analysis_output_+=bytes;
    });
    connect(&analysis_process_,&QProcess::readyReadStandardError,this,[this]{
        analysis_error_=(analysis_error_+analysis_process_.readAllStandardError()).right(2048);
    });
    connect(&analysis_process_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
        if(error==QProcess::FailedToStart){analysis_error_=analysis_process_.errorString().toUtf8();finish_analysis(-1,QProcess::CrashExit);}
    });
    connect(&analysis_process_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus status){finish_analysis(code,status);});
    hide();
}

LibraryDetails::~LibraryDetails(){
    debounce_.stop();deadline_.stop();analysis_debounce_.stop();
    for(auto* child:{&process_,&analysis_process_}){
        QObject::disconnect(child,nullptr,this,nullptr);
        if(child->state()!=QProcess::NotRunning){child->kill();child->waitForFinished(1000);}
    }
}
void LibraryDetails::set_preview_command(PreviewCommand command){command_=std::move(command);}
void LibraryDetails::set_preview_cache(PreviewLookup lookup,PreviewStore store,PreviewBusy busy,PreviewReserve reserve){
    lookup_=std::move(lookup);store_=std::move(store);busy_=std::move(busy);reserve_=std::move(reserve);
}
void LibraryDetails::set_analysis_action(AnalysisAction action){analysis_action_=std::move(action);}
void LibraryDetails::set_analysis_command(AnalysisCommand command){analysis_command_=std::move(command);}

void LibraryDetails::showEvent(QShowEvent* event){
    QFrame::showEvent(event);
    if(!selected_.isEmpty()&&analysis_command_)analysis_debounce_.start();
    if(!selected_.isEmpty()&&(media_kind(selected_)=="image"||media_kind(selected_)=="video"))debounce_.start();
}
void LibraryDetails::hideEvent(QHideEvent* event){
    analysis_debounce_.stop();debounce_.stop();QFrame::hideEvent(event);
}

void LibraryDetails::clear(){
    ++generation_;selected_.clear();debounce_.stop();analysis_debounce_.stop();
    if(reserve_)reserve_(QString());
    page_keys_.clear();results_.clear();
    preview_->clear();name_->clear();type_->clear();size_->clear();path_->clear();modified_->clear();hide();
}

void LibraryDetails::select_file(const QString& source){
    const QFileInfo info(source);
    if(!info.isFile()||info.isSymLink()){clear();return;}
    const auto canonical=info.canonicalFilePath();
    if(canonical.isEmpty()){clear();return;}
    if(selected_==canonical&&selected_size_==info.size()&&selected_mtime_==info.lastModified().toMSecsSinceEpoch()&&!isHidden())return;
    ++generation_;selected_=canonical;selected_size_=info.size();selected_mtime_=info.lastModified().toMSecsSinceEpoch();
    results_.clear();analysis_debounce_.stop();debounce_.stop();
    name_->setPlainText(info.fileName());name_->setToolTip(info.fileName());
    type_->setText(info.suffix().isEmpty()?QString("File"):info.suffix().toUpper()+" file");size_->setText(QLocale().formattedDataSize(info.size()));
    const auto full_path=QDir::toNativeSeparators(info.absoluteFilePath());path_->setPlainText(full_path);path_->setToolTip(full_path);
    modified_->setText(QLocale().toString(info.lastModified(),QLocale::ShortFormat));
    const auto kind=media_kind(selected_);
    if(reserve_)reserve_(kind=="image"||kind=="video"?selected_:QString());
    page_keys_=QStringList{"properties"};
    if(!kind.isEmpty())page_keys_<<kind;
    if(kind=="image")page_keys_<<"heatmaps";
    if(kind=="video")page_keys_<<"video-dense"<<"audio";
    preview_->clear();preview_->setPixmap(desktop_icon(DesktopGlyph::Files,QColor("#771719")).pixmap(48,48));
    show_page(0);show();
    if(kind=="image"||kind=="video"){
        const auto cached=lookup_?lookup_(selected_):QPixmap();
        if(!cached.isNull())preview_->setPixmap(cached.scaled(254,134,Qt::KeepAspectRatio,Qt::SmoothTransformation));
        else debounce_.start();
    }
    if(!kind.isEmpty()&&analysis_command_)analysis_debounce_.start();
}

void LibraryDetails::show_page(int index){
    if(index<0||index>=page_keys_.size())return;
    page_number_->setProperty("index",index);
    page_number_->setText(QString("%1 / %2").arg(index+1).arg(page_keys_.size()));
    previous_->setEnabled(index>0);next_->setEnabled(index+1<page_keys_.size());
    page_title_->setText(title_for(page_keys_.at(index)));pages_->setCurrentIndex(index==0?0:1);
    refresh_page();
    if(analysis_command_)analysis_debounce_.start();
}

void LibraryDetails::refresh_page(){
    const auto key=page_keys_.value(page_number_->property("index").toInt());
    if(key=="properties"||key.isEmpty())return;
    const auto result=results_.value(key);
    analysis_scope_->setText(key=="heatmaps"?"":result.status.isEmpty()?"Pending":result.status);
    metrics_->setText(result.summary);metrics_->setVisible(!result.summary.isEmpty());
    advanced_->setVisible(key=="heatmaps");report_->setVisible(!result.report.isEmpty());
}

void LibraryDetails::set_result(const QString& kind,Result result){results_.insert(kind,std::move(result));refresh_page();}

void LibraryDetails::schedule_analysis(){
    if(!isVisible()||selected_.isEmpty()||!analysis_command_||analysis_process_.state()!=QProcess::NotRunning||!analysis_kind_.isEmpty())return;
    auto order=page_keys_;
    const auto current=page_keys_.value(page_number_->property("index").toInt());
    if(order.removeOne(current))order.prepend(current);
    for(const auto& kind:order){
        if(kind=="properties"||kind=="heatmaps"||results_.contains(kind))continue;
        const auto invocation=analysis_command_(selected_,kind);
        if(invocation.size()<2){set_result(kind,{"","Analysis runtime unavailable",""});continue;}
        analysis_source_=selected_;analysis_kind_=kind;analysis_generation_=generation_;
        analysis_size_=selected_size_;analysis_mtime_=selected_mtime_;
        analysis_output_.clear();analysis_error_.clear();analysis_overflow_=false;
        set_result(kind,{"","Analyzing...",""});
        analysis_process_.setProgram(invocation.first());analysis_process_.setArguments(invocation.mid(1));analysis_process_.start();return;
    }
}

void LibraryDetails::finish_analysis(int code,QProcess::ExitStatus status){
    if(analysis_kind_.isEmpty())return;
    const auto tail=analysis_process_.readAllStandardOutput();
    if(analysis_output_.size()+tail.size()>result_limit)analysis_overflow_=true;else analysis_output_+=tail;
    analysis_error_=(analysis_error_+analysis_process_.readAllStandardError()).right(2048);
    const auto kind=analysis_kind_;analysis_kind_.clear();
    if(analysis_generation_==generation_&&analysis_source_==selected_){
        const QFileInfo current(selected_);
        if(!current.isFile()||current.size()!=analysis_size_||current.lastModified().toMSecsSinceEpoch()!=analysis_mtime_)
            set_result(kind,{"","File changed during analysis",""});
        else if(code==0&&status==QProcess::NormalExit&&!analysis_overflow_){
            const auto doc=QJsonDocument::fromJson(analysis_output_);
            if(doc.isObject()&&doc.object().value("review_only").toBool())show_analysis(selected_,kind,doc.object());
            else set_result(kind,{"","Invalid analysis evidence",""});
        }else{
            const auto error=QString::fromUtf8(analysis_error_).trimmed();
            set_result(kind,{"",analysis_overflow_?"Analysis output exceeded limit":error.isEmpty()?"Analysis failed":error.left(240),""});
        }
    }
    analysis_output_.clear();analysis_error_.clear();analysis_source_.clear();
    if(!selected_.isEmpty()&&isVisible())analysis_debounce_.start();
}

void LibraryDetails::request_preview(){
    if(!isVisible()||selected_.isEmpty()||!command_||process_.state()!=QProcess::NotRunning)return;
    const auto kind=media_kind(selected_);
    if(kind!="image"&&kind!="video")return;
    const auto cached=lookup_?lookup_(selected_):QPixmap();
    if(!cached.isNull()){preview_->setPixmap(cached.scaled(254,134,Qt::KeepAspectRatio,Qt::SmoothTransformation));return;}
    if(busy_&&busy_(selected_)){debounce_.start();return;}
    const auto invocation=command_(selected_);
    if(invocation.size()<2){preview_->setText("Preview unavailable");return;}
    const QFileInfo info(selected_);
    if(!info.isFile()||info.isSymLink())return;
    running_=selected_;running_size_=info.size();running_mtime_=info.lastModified().toMSecsSinceEpoch();
    output_.clear();overflow_=false;process_.setProgram(invocation.first());process_.setArguments(invocation.mid(1));
    deadline_.start();process_.start();
}
void LibraryDetails::finish_preview(int code,QProcess::ExitStatus status){
    if(running_.isEmpty())return;
    deadline_.stop();const auto tail=process_.readAllStandardOutput();
    if(output_.size()+tail.size()>result_limit)overflow_=true;else output_+=tail;
    const QFileInfo info(running_);
    const auto valid=info.isFile()&&!info.isSymLink()&&info.canonicalFilePath()==running_&&info.size()==running_size_&&info.lastModified().toMSecsSinceEpoch()==running_mtime_;
    const auto image=valid&&code==0&&status==QProcess::NormalExit&&!overflow_?LibraryThumbnails::parse_preview(output_):QImage();
    if(!image.isNull()){
        const auto pixmap=QPixmap::fromImage(image);if(store_)store_(running_,pixmap);
        if(selected_==running_)preview_->setPixmap(pixmap.scaled(254,134,Qt::KeepAspectRatio,Qt::SmoothTransformation));
    }else if(selected_==running_)preview_->setText("Preview unavailable");
    const bool pending=!selected_.isEmpty()&&selected_!=running_;
    running_.clear();output_.clear();if(pending&&isVisible())debounce_.start();
}
QString LibraryDetails::media_kind(const QString& source){
    const auto suffix="*."+QFileInfo(source).suffix().toLower();
    if(LibraryView::patterns(LibraryView::Mode::Images).contains(suffix))return "image";
    if(LibraryView::patterns(LibraryView::Mode::Videos).contains(suffix))return "video";
    if(LibraryView::patterns(LibraryView::Mode::Audio).contains(suffix))return "audio";
    return {};
}
void LibraryDetails::show_analysis(const QString& source,const QString& kind,const QJsonObject& result){
    if(selected_.isEmpty()||QFileInfo(source).canonicalFilePath()!=selected_||!page_keys_.contains(kind)||!result.value("review_only").toBool())return;
    QStringList summary;
    const auto add=[&](const QString& title,const QJsonValue& value){
        if(value.isDouble()&&summary.size()<7)summary<<title+": "+QString::number(value.toDouble(),'g',6);
    };
    add("Width",result.value("width"));add("Height",result.value("height"));
    const auto quality=result.value("quality").toObject();
    add("Mean luminance",quality.value("mean_luma"));add("Edge energy",quality.value("edge_energy"));add("Clipped fraction",quality.value("clipped_fraction"));
    add("Noise proxy",quality.value("flat_noise_proxy"));add("Laplacian energy",quality.value("laplacian_energy"));
    const auto audio=result.value("audio").toObject();
    add("RMS",audio.value("rms"));add("Peak",audio.value("peak"));add("Clipped fraction",audio.value("clipped_fraction"));
    if(summary.isEmpty()){
        for(auto it=result.begin();it!=result.end()&&summary.size()<6;++it){
            if(it.value().isDouble()){auto key=it.key();key.replace('_',' ');add(key,it.value());}
        }
    }
    set_result(kind,{summary.join('\n'),"",QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact))});
}
void LibraryDetails::show_analysis_error(const QString& source,const QString& error){
    if(selected_.isEmpty()||QFileInfo(source).canonicalFilePath()!=selected_)return;
    const auto key=page_keys_.value(page_number_->property("index").toInt());
    if(key!="properties"&&!key.isEmpty())set_result(key,{"",error.left(240),""});
}
