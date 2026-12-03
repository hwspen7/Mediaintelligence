#include "library_details.hpp"
#include "library_thumbnails.hpp"
#include "icons.hpp"
#include "../views/library.hpp"
#include <QJsonArray>
#include <QTextOption>
#include <QTextDocument>
#include <QtWidgets>
#include <QFileInfo>
#include <QImage>
#include <QPixmap>
#include <QDebug>
#include <QDateTime>
#include <QDir>
#include <QLocale>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <utility>

LibraryDetails::LibraryDetails(QWidget* parent):QFrame(parent){
    setObjectName("libraryDetails");
    setFixedWidth(300);
    setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Expanding);
    auto* outer=new QVBoxLayout(this);
    outer->setContentsMargins(12,10,12,10);
    outer->setSpacing(6);
    auto* header=new QHBoxLayout;
    auto* title=new QLabel("Details");
    title->setObjectName("sectionTitle");
    header->addWidget(title);
    header->addStretch();
    auto* close=new QPushButton(QString::fromUtf8("\xC3\x97"));
    close->setObjectName("libraryDetailsClose");
    close->setAccessibleName("Close details");
    close->setFixedSize(26,26);
    header->addWidget(close);
    outer->addLayout(header);
    auto* scroll=new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setObjectName("libraryDetailScroll");
    auto* content=new QWidget;
    content->setObjectName("libraryDetailContent");
    content->setMinimumWidth(0);
    auto* column=new QVBoxLayout(content);
    column->setContentsMargins(0,0,0,0);
    column->setSpacing(6);
    preview_=new QLabel;
    preview_->setObjectName("libraryPreview");
    preview_->setAlignment(Qt::AlignCenter);
    preview_->setFixedHeight(156);
    preview_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    preview_->setMinimumWidth(0);
    preview_->setWordWrap(true);
    column->addWidget(preview_);
    const auto wrapped=[](const QString& key,int height){
        auto* edit=new QTextEdit;
        edit->setObjectName(key);
        edit->setReadOnly(true);
        edit->setAcceptRichText(false);
        edit->setFrameShape(QFrame::NoFrame);
        edit->setLineWrapMode(QTextEdit::WidgetWidth);
        edit->setWordWrapMode(QTextOption::WrapAnywhere);
        edit->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        edit->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        edit->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
        edit->document()->setDocumentMargin(0);
        edit->setFixedHeight(height);
        return edit;
    };
    name_=wrapped("libraryDetailName",42);
    auto name_font=name_->font();name_font.setBold(true);name_->setFont(name_font);
    column->addWidget(name_);
    auto* properties_title=new QLabel("Properties");
    properties_title->setObjectName("sectionTitle");
    column->addWidget(properties_title);
    auto* form=new QFormLayout;
    form->setContentsMargins(0,0,0,0);
    form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setLabelAlignment(Qt::AlignLeft);
    form->setHorizontalSpacing(12);
    form->setVerticalSpacing(4);
    const auto field=[form](const QString& label){
        auto* value=new QLabel;
        value->setTextFormat(Qt::PlainText);
        value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        value->setWordWrap(true);
        value->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
        form->addRow(label,value);
        return value;
    };
    type_=field("Type");
    size_=field("Size");
    modified_=field("Modified");
    column->addLayout(form);
    auto* location_title=new QLabel("Location");
    column->addWidget(location_title);
    path_=wrapped("libraryDetailPath",42);
    column->addWidget(path_);
    analysis_panel_=new QWidget;
    analysis_panel_->setObjectName("libraryAnalysis");
    auto* analysis_layout=new QVBoxLayout(analysis_panel_);
    analysis_layout->setContentsMargins(0,5,0,0);
    analysis_layout->setSpacing(5);
    auto* analysis_title=new QLabel("Analysis");
    analysis_title->setObjectName("sectionTitle");
    analysis_layout->addWidget(analysis_title);
    quality_=new QPushButton("Analyze quality");
    quality_->setObjectName("libraryAnalyzeQuality");
    quality_->setProperty("role","primary");
    advanced_=new QPushButton("Evidence heatmaps");
    advanced_->setObjectName("libraryAnalyzeAdvanced");
    audio_=new QPushButton("Audio quality");
    audio_->setObjectName("libraryAnalyzeAudio");
    for(auto* control:{quality_,advanced_,audio_})analysis_layout->addWidget(control);
    analysis_scope_=new QLabel;
    analysis_scope_->setObjectName("libraryAnalysisScope");
    analysis_scope_->setWordWrap(true);
    analysis_scope_->setTextFormat(Qt::PlainText);
    analysis_scope_->hide();
    analysis_layout->addWidget(analysis_scope_);
    metrics_=new QLabel;
    metrics_->setObjectName("libraryAnalysisMetrics");
    metrics_->setTextFormat(Qt::PlainText);
    metrics_->setWordWrap(true);
    metrics_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    metrics_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    metrics_->hide();
    analysis_layout->addWidget(metrics_);
    report_=new QPushButton("Full report");
    report_->setObjectName("libraryFullReport");
    report_->hide();
    analysis_layout->addWidget(report_);
    connect(report_,&QPushButton::clicked,this,[this]{
        if(report_text_.isEmpty())return;
        QDialog dialog(this);
        dialog.setWindowTitle("Analysis report");
        dialog.resize(660,520);
        auto* layout=new QVBoxLayout(&dialog);
        auto* text=new QPlainTextEdit;
        text->setReadOnly(true);text->setPlainText(report_text_);
        layout->addWidget(text);
        auto* close_button=new QDialogButtonBox(QDialogButtonBox::Close);
        connect(close_button,&QDialogButtonBox::rejected,&dialog,&QDialog::reject);
        layout->addWidget(close_button);dialog.exec();
    });
    column->addWidget(analysis_panel_);
    connect(quality_,&QPushButton::clicked,this,[this]{if(analysis_action_&&!selected_.isEmpty())analysis_action_(selected_,media_kind(selected_));});
    connect(advanced_,&QPushButton::clicked,this,[this]{if(analysis_action_&&!selected_.isEmpty())analysis_action_(selected_,media_kind(selected_)=="image"?"heatmaps":"video-dense");});
    connect(audio_,&QPushButton::clicked,this,[this]{if(analysis_action_&&!selected_.isEmpty())analysis_action_(selected_,"audio");});
    column->addStretch();
    scroll->setWidget(content);
    outer->addWidget(scroll,1);
    connect(close,&QPushButton::clicked,this,[this]{clear();});
    debounce_.setSingleShot(true);
    debounce_.setInterval(180);
    deadline_.setSingleShot(true);
    deadline_.setInterval(20000);
    connect(&debounce_,&QTimer::timeout,this,[this]{request_preview();});
    connect(&deadline_,&QTimer::timeout,this,[this]{overflow_=true;process_.kill();});
    connect(&process_,&QProcess::readyReadStandardOutput,this,[this]{
        const auto bytes=process_.readAllStandardOutput();
        if(output_.size()+bytes.size()>1024*1024){overflow_=true;process_.kill();return;}
        output_+=bytes;
    });
    connect(&process_,&QProcess::readyReadStandardError,this,[this]{
        const auto diagnostic=process_.readAllStandardError().left(512);
        if(!diagnostic.isEmpty())qWarning().noquote()<<"Library preview:"<<QString::fromUtf8(diagnostic);
    });
    connect(&process_,&QProcess::errorOccurred,this,[this](QProcess::ProcessError error){
        if(error!=QProcess::FailedToStart)return;
        deadline_.stop();
        if(selected_==running_)preview_->setText("Preview unavailable");
        const bool pending=!selected_.isEmpty()&&selected_!=running_;
        running_.clear();
        if(pending)debounce_.start();
    });
    connect(&process_,qOverload<int,QProcess::ExitStatus>(&QProcess::finished),this,[this](int code,QProcess::ExitStatus status){finish_preview(code,status);});
    hide();
}

LibraryDetails::~LibraryDetails(){
    debounce_.stop();
    deadline_.stop();
    QObject::disconnect(&process_,nullptr,this,nullptr);
    if(process_.state()!=QProcess::NotRunning){process_.kill();process_.waitForFinished(1000);}
}

void LibraryDetails::set_preview_command(PreviewCommand command){command_=std::move(command);}

void LibraryDetails::clear(){
    selected_.clear();
    debounce_.stop();
    preview_->clear();name_->clear();type_->clear();size_->clear();path_->clear();modified_->clear();
    metrics_->clear();metrics_->hide();analysis_scope_->hide();report_->hide();report_text_.clear();analysis_panel_->hide();
    hide();
}

void LibraryDetails::select_file(const QString& source){
    const QFileInfo info(source);
    if(!info.isFile()||info.isSymLink()){clear();return;}
    selected_=info.canonicalFilePath();
    if(selected_.isEmpty()){clear();return;}
    name_->setPlainText(info.fileName());
    name_->setToolTip(info.fileName());
    type_->setText(info.suffix().isEmpty()?QString("File"):info.suffix().toUpper()+" file");
    size_->setText(QLocale().formattedDataSize(info.size()));
    const auto full_path=QDir::toNativeSeparators(info.absoluteFilePath());
    path_->setPlainText(full_path);
    path_->setToolTip(full_path);
    modified_->setText(QLocale().toString(info.lastModified(),QLocale::ShortFormat));
    const auto kind=media_kind(selected_);
    metrics_->clear();metrics_->hide();analysis_scope_->hide();report_->hide();report_text_.clear();
    analysis_panel_->setVisible(!kind.isEmpty());
    quality_->setText(kind=="image"?"Image quality":kind=="video"?"Video quality":"Audio quality");
    advanced_->setText(kind=="image"?"Evidence heatmaps":"Dense video analysis");
    advanced_->setVisible(kind=="image"||kind=="video");
    audio_->setVisible(kind=="video");
    preview_->clear();
    preview_->setPixmap(desktop_icon(DesktopGlyph::Files,QColor("#771719")).pixmap(48,48));
    show();
    if(kind=="image"||kind=="video")debounce_.start();
}

void LibraryDetails::request_preview(){
    if(selected_.isEmpty()||!command_||process_.state()!=QProcess::NotRunning)return;
    const auto invocation=command_(selected_);
    if(invocation.size()<2){preview_->setText("Preview unavailable");return;}
    const QFileInfo info(selected_);
    if(!info.isFile()||info.isSymLink())return;
    running_=selected_;
    running_size_=info.size();
    running_mtime_=info.lastModified().toMSecsSinceEpoch();
    output_.clear();overflow_=false;
    process_.setProgram(invocation.first());
    process_.setArguments(invocation.mid(1));
    preview_->setText("Loading preview...");
    deadline_.start();
    process_.start();
}

void LibraryDetails::finish_preview(int exit_code,QProcess::ExitStatus status){
    deadline_.stop();
    const auto tail=process_.readAllStandardOutput();
    if(output_.size()+tail.size()>1024*1024)overflow_=true;
    else output_+=tail;
    if(!selected_.isEmpty()&&selected_==running_){
        const QFileInfo info(selected_);
        bool displayed=false;
        if(exit_code==0&&status==QProcess::NormalExit&&!overflow_&&info.isFile()&&!info.isSymLink()&&
            info.canonicalFilePath()==running_&&info.size()==running_size_&&info.lastModified().toMSecsSinceEpoch()==running_mtime_){
            const auto image=LibraryThumbnails::parse_preview(output_);
            if(!image.isNull()){
                preview_->setPixmap(QPixmap::fromImage(image).scaled(254,146,Qt::KeepAspectRatio,Qt::SmoothTransformation));
                displayed=true;
            }
        }
        if(!displayed)preview_->setText("Preview unavailable");
    }
    const bool pending=!selected_.isEmpty()&&selected_!=running_;
    running_.clear();
    output_.clear();
    if(pending)debounce_.start();
}

QString LibraryDetails::media_kind(const QString& source){
    const auto suffix="*."+QFileInfo(source).suffix().toLower();
    if(LibraryView::patterns(LibraryView::Mode::Images).contains(suffix))return "image";
    if(LibraryView::patterns(LibraryView::Mode::Videos).contains(suffix))return "video";
    if(LibraryView::patterns(LibraryView::Mode::Audio).contains(suffix))return "audio";
    return {};
}

void LibraryDetails::set_analysis_action(AnalysisAction action){analysis_action_=std::move(action);}

void LibraryDetails::show_analysis(const QString& source,const QString& kind,const QJsonObject& result){
    if(selected_.isEmpty()||QFileInfo(source).canonicalFilePath()!=selected_||result.isEmpty()||!result.value("review_only").toBool())return;
    const auto label=[](QString key){
        key.replace('_',' ');
        if(!key.isEmpty())key[0]=key.at(0).toUpper();
        return key;
    };
    QStringList summary,full;
    int count=0;
    std::function<void(const QString&,const QJsonValue&,int)> flatten;
    flatten=[&](const QString& key,const QJsonValue& value,int depth){
        if(depth>8||count>=4096)return;
        if(value.isObject()){
            const auto object=value.toObject();
            for(auto it=object.begin();it!=object.end();++it)flatten(key.isEmpty()?label(it.key()):key+" / "+label(it.key()),it.value(),depth+1);
        }else if(value.isArray()){
            const auto array=value.toArray();
            for(qsizetype i=0;i<array.size();++i)flatten(key+" / "+QString::number(i+1),array.at(i),depth+1);
        }else{
            ++count;
            QString display;
            if(value.isDouble())display=QString::number(value.toDouble(),'g',8);
            else if(value.isBool())display=value.toBool()?"Yes":"No";
            else if(value.isString())display=value.toString();
            else display="Not available";
            full<<key+": "+display;
        }
    };
    for(auto it=result.begin();it!=result.end();++it)if(it.key()!="review_only")flatten(label(it.key()),it.value(),0);
    // Prefer interpretable native measurements; do not invent normalized scores.
    const auto add=[&](const QString& title,const QJsonValue& value){
        if(value.isDouble())summary<<title+": "+QString::number(value.toDouble(),'g',6);
    };
    add("Width",result.value("width"));add("Height",result.value("height"));
    const auto quality=result.value("quality").toObject();
    add("Mean luminance",quality.value("mean_luma"));add("Edge energy",quality.value("edge_energy"));
    add("Clipped fraction",quality.value("clipped_fraction"));
    const auto audio=result.value("audio").toObject();
    add("RMS",audio.value("rms"));add("Peak",audio.value("peak"));add("Clipped fraction",audio.value("clipped_fraction"));
    if(summary.isEmpty())for(const auto& line:full){if(summary.size()>=5)break;if(line.size()<=90)summary<<line;}
    metrics_->setText(summary.join('\n'));metrics_->setVisible(!summary.isEmpty());
    report_text_=QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Indented));
    report_->setVisible(!report_text_.isEmpty());
    analysis_scope_->setText(kind=="video-dense"?"Dense sampled video diagnostics":kind=="video"?"Sampled video diagnostics":kind=="audio"?"Decoded audio diagnostics":"Image quality diagnostics");
    analysis_scope_->show();
}

void LibraryDetails::show_analysis_error(const QString& source,const QString& error){
    if(selected_.isEmpty()||QFileInfo(source).canonicalFilePath()!=selected_)return;
    metrics_->clear();metrics_->hide();report_text_.clear();report_->hide();
    analysis_scope_->setText(error.left(600));analysis_scope_->show();
}
