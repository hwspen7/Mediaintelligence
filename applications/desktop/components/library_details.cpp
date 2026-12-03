#include "library_details.hpp"
#include "icons.hpp"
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
    setFixedWidth(268);
    auto* outer=new QVBoxLayout(this);
    outer->setContentsMargins(12,12,12,12);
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
    column->setSpacing(12);
    preview_=new QLabel;
    preview_->setObjectName("libraryPreview");
    preview_->setAlignment(Qt::AlignCenter);
    preview_->setFixedHeight(156);
    preview_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    preview_->setMinimumWidth(0);
    preview_->setWordWrap(true);
    column->addWidget(preview_);
    name_=new QLabel;
    name_->setObjectName("libraryDetailName");
    name_->setTextFormat(Qt::PlainText);
    name_->setWordWrap(true);
    name_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    name_->setMinimumWidth(0);
    name_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    column->addWidget(name_);
    auto* form=new QFormLayout;
    form->setRowWrapPolicy(QFormLayout::WrapAllRows);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setVerticalSpacing(6);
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
    path_=field("Location");
    modified_=field("Modified");
    column->addLayout(form);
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
    hide();
}

void LibraryDetails::select_file(const QString& source){
    const QFileInfo info(source);
    if(!info.isFile()||info.isSymLink()){clear();return;}
    selected_=info.canonicalFilePath();
    if(selected_.isEmpty()){clear();return;}
    name_->setText(info.fileName());
    name_->setToolTip(info.fileName());
    type_->setText(info.suffix().isEmpty()?QString("File"):info.suffix().toUpper()+" file");
    size_->setText(QLocale().formattedDataSize(info.size()));
    const auto full_path=QDir::toNativeSeparators(info.absoluteFilePath());
    path_->setText(path_->fontMetrics().elidedText(full_path,Qt::ElideMiddle,216));
    path_->setToolTip(full_path);
    modified_->setText(QLocale().toString(info.lastModified(),QLocale::ShortFormat));
    preview_->clear();
    preview_->setPixmap(desktop_icon(DesktopGlyph::Files,QColor("#771719")).pixmap(48,48));
    show();
    debounce_.start();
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
            QJsonParseError error{};
            const auto document=QJsonDocument::fromJson(output_,&error);
            if(error.error==QJsonParseError::NoError&&document.isObject()){
                const auto result=document.object();
                const int w=result.value("width").toInt(),h=result.value("height").toInt();
                const auto hex=result.value("rgb_hex").toString().toLatin1();
                const auto digest=result.value("source_sha256").toString();
                if(w>0&&h>0&&w<=192&&h<=192&&hex.size()==w*h*6&&
                    QRegularExpression("^[0-9a-f]{64}$").match(digest).hasMatch()&&
                    QRegularExpression("^[0-9a-fA-F]+$").match(QString::fromLatin1(hex)).hasMatch()){
                    const auto rgb=QByteArray::fromHex(hex);
                    if(rgb.size()==w*h*3){
                        const QImage image(reinterpret_cast<const uchar*>(rgb.constData()),w,h,w*3,QImage::Format_RGB888);
                        preview_->setPixmap(QPixmap::fromImage(image.copy()).scaled(220,146,Qt::KeepAspectRatio,Qt::SmoothTransformation));
                        displayed=true;
                    }
                }
            }
        }
        if(!displayed)preview_->setText("Preview unavailable");
    }
    const bool pending=!selected_.isEmpty()&&selected_!=running_;
    running_.clear();
    output_.clear();
    if(pending)debounce_.start();
}
