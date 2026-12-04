#include "library_details.hpp"
#include "library_report_format.hpp"
#include "../analysis_review.hpp"
#include "library_thumbnails.hpp"
#include "icons.hpp"
#include "../views/library.hpp"
#include <QtWidgets>
#include <QTextOption>
#include <QTextDocument>
#include <QDebug>
#include <QTextLayout>
#include <QFontMetrics>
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
    if(key=="precision")return "Native sample statistics";
    if(key=="color")return "Color and alpha evidence";
    if(key=="image")return "Image quality";
    if(key=="video")return "Video quality";
    if(key=="video-dense")return "Dense video analysis";
    if(key=="audio")return "Audio quality";
    return "Properties";
}
}

LibraryDetails::LibraryDetails(QWidget* parent):QFrame(parent){
    setObjectName("libraryDetails");
    setFixedWidth(300);
    setSizePolicy(QSizePolicy::Fixed,QSizePolicy::Expanding);
    auto* outer=new QVBoxLayout(this);
    outer->setContentsMargins(9,8,9,8);
    outer->setSpacing(3);
    auto* header=new QHBoxLayout;
    auto* title=new QLabel("Details");
    title->setObjectName("sectionTitle");
    header->setContentsMargins(0,0,0,0);
    header->addWidget(title,0,Qt::AlignVCenter);header->addStretch();
    auto* close=new QPushButton(QString::fromUtf8("\xC3\x97"));
    close->setObjectName("libraryDetailsClose");close->setAccessibleName("Close details");close->setFixedSize(22,22);
    header->addWidget(close,0,Qt::AlignVCenter);outer->addLayout(header);
    preview_=new QLabel;
    preview_->setObjectName("libraryPreview");preview_->setAlignment(Qt::AlignCenter);
    preview_->setFixedHeight(132);preview_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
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
    name_=new QLabel;
    name_->setObjectName("libraryDetailName");
    name_->setTextFormat(Qt::PlainText);
    name_->setAlignment(Qt::AlignLeft|Qt::AlignTop);
    name_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    name_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    auto name_font=name_->font();name_font.setBold(true);name_->setFont(name_font);
    name_->installEventFilter(this);outer->addWidget(name_);
    category_bar_=new QWidget;
    category_bar_->setObjectName("libraryDetailCategories");
    auto* category_layout=new QHBoxLayout(category_bar_);
    category_layout->setContentsMargins(2,2,2,2);
    category_layout->setSpacing(2);
    auto* group=new QButtonGroup(category_bar_);
    group->setExclusive(true);
    for(int i=0;i<4;++i){
        auto* button=new QPushButton;
        button->setObjectName(QString("libraryDetailCategory%1").arg(i));
        button->setProperty("detailCategory",true);
        button->setCheckable(true);
        button->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Fixed);
        button->setMinimumWidth(0);button->setFixedHeight(23);
        group->addButton(button,i);category_buttons_.append(button);
        category_layout->addWidget(button,1);
        connect(button,&QPushButton::clicked,this,[this,i]{show_page(i);});
    }
    outer->addWidget(category_bar_);
    page_title_=new QLabel("Properties");
    page_title_->setObjectName("libraryDetailSection");
    page_title_->setAlignment(Qt::AlignLeft|Qt::AlignVCenter);
    page_title_->setIndent(0);page_title_->setMargin(0);
    outer->addWidget(page_title_);
    pages_=new QStackedWidget;pages_->setObjectName("libraryDetailPages");pages_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);
    auto* properties=new QWidget;auto* column=new QVBoxLayout(properties);column->setContentsMargins(0,0,0,0);column->setSpacing(4);
    auto* form=new QFormLayout;form->setContentsMargins(0,0,0,0);form->setHorizontalSpacing(8);form->setVerticalSpacing(3);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    const auto field=[form](const QString& label){
        auto* value=new QLabel;value->setTextFormat(Qt::PlainText);value->setTextInteractionFlags(Qt::TextSelectableByMouse);
        value->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);value->setAlignment(Qt::AlignRight|Qt::AlignVCenter);form->addRow(label,value);return value;
    };
    type_=field("Type");size_=field("Size");modified_=field("Modified");column->addLayout(form);
    column->addWidget(new QLabel("Location"));path_=wrapped("libraryDetailPath",54);column->addWidget(path_);column->addStretch();
    pages_->addWidget(properties);
    auto* analysis=new QWidget;auto* analysis_layout=new QVBoxLayout(analysis);analysis_layout->setContentsMargins(0,0,0,0);analysis_layout->setSpacing(3);
    analysis_scope_=new QLabel;analysis_scope_->setObjectName("libraryAnalysisScope");analysis_scope_->setWordWrap(true);analysis_scope_->setTextFormat(Qt::PlainText);
    analysis_scope_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);analysis_scope_->setAlignment(Qt::AlignTop|Qt::AlignLeft);analysis_layout->addWidget(analysis_scope_);
    metrics_=new QLabel;metrics_->setObjectName("libraryAnalysisMetrics");metrics_->setTextFormat(Qt::RichText);metrics_->setWordWrap(false);
    metrics_->setMargin(0);metrics_->setIndent(0);metrics_->installEventFilter(this);
    pages_->installEventFilter(this);
    metrics_->setAlignment(Qt::AlignTop|Qt::AlignLeft);metrics_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    metrics_->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Ignored);analysis_layout->addWidget(metrics_,1);

    metrics_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(metrics_,&QLabel::customContextMenuRequested,this,[this](const QPoint& point){
        const auto report=exact_report();
        if(report.isEmpty())return;
        QMenu menu(this);
        auto* copy=menu.addAction("Copy exact values");
        auto* raw=menu.addAction("Copy complete JSON evidence");
        const auto selected=menu.exec(metrics_->mapToGlobal(point));
        if(selected==copy)QApplication::clipboard()->setText(report);
        else if(selected==raw)QApplication::clipboard()->setText(raw_report());
    });
    pages_->addWidget(analysis);outer->addWidget(pages_,1);
    auto* footer=new QHBoxLayout;footer->setSpacing(8);
    previous_=new QPushButton;previous_->setObjectName("libraryDetailPrevious");previous_->setText(QString::fromUtf8("\xE2\x80\xB9"));previous_->setAccessibleName("Previous analysis page");previous_->setFixedSize(30,25);
    next_=new QPushButton;next_->setObjectName("libraryDetailNext");next_->setText(QString::fromUtf8("\xE2\x80\xBA"));next_->setAccessibleName("Next analysis page");next_->setFixedSize(30,25);
    page_number_=new QLabel;page_number_->setObjectName("libraryDetailPageNumber");page_number_->setAlignment(Qt::AlignCenter);
    footer->addWidget(previous_);footer->addWidget(page_number_,1);footer->addWidget(next_);outer->addLayout(footer);
    connect(previous_,&QPushButton::clicked,this,[this]{turn_page(-1);});
    connect(next_,&QPushButton::clicked,this,[this]{turn_page(1);});
    connect(close,&QPushButton::clicked,this,[this]{clear();});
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
void LibraryDetails::set_analysis_command(AnalysisCommand command){analysis_command_=std::move(command);}
QString LibraryDetails::exact_report() const{
    const auto it=results_.constFind(page_keys_.value(page_number_->property("index").toInt()));
    return it==results_.cend()?QString():it->report;
}
QString LibraryDetails::raw_report() const{
    const auto it=results_.constFind(page_keys_.value(page_number_->property("index").toInt()));
    return it==results_.cend()?QString():it->raw_json;
}

void LibraryDetails::showEvent(QShowEvent* event){
    QFrame::showEvent(event);
    if(!selected_.isEmpty()&&analysis_command_)analysis_debounce_.start();
    if(!selected_.isEmpty()&&!media_kind(selected_).isEmpty())debounce_.start();
}
void LibraryDetails::hideEvent(QHideEvent* event){
    analysis_debounce_.stop();debounce_.stop();QFrame::hideEvent(event);
}

void LibraryDetails::clear(){
    ++generation_;selected_.clear();debounce_.stop();analysis_debounce_.stop();
    if(reserve_)reserve_(QString());
    page_keys_.clear();results_.clear();report_pages_.clear();paginated_kind_.clear();report_index_=0;
    full_name_.clear();preview_->clear();name_->clear();type_->clear();size_->clear();path_->clear();modified_->clear();hide();
}

void LibraryDetails::select_file(const QString& source){
    const QFileInfo info(source);
    if(!info.isFile()||info.isSymLink()){clear();return;}
    const auto canonical=info.canonicalFilePath();
    if(canonical.isEmpty()){clear();return;}
    if(selected_==canonical&&selected_size_==info.size()&&selected_mtime_==info.lastModified().toMSecsSinceEpoch()&&!isHidden())return;
    ++generation_;selected_=canonical;selected_size_=info.size();selected_mtime_=info.lastModified().toMSecsSinceEpoch();
    results_.clear();analysis_debounce_.stop();debounce_.stop();
    full_name_=info.fileName();name_->setToolTip(full_name_);update_filename();
    type_->setText(info.suffix().isEmpty()?QString("File"):info.suffix().toUpper()+" file");size_->setText(QLocale().formattedDataSize(info.size()));
    const auto full_path=QDir::toNativeSeparators(info.absoluteFilePath());path_->setPlainText(full_path);path_->setToolTip(full_path);
    modified_->setText(QLocale().toString(info.lastModified(),QLocale::ShortFormat));
    const auto kind=media_kind(selected_);
    if(reserve_)reserve_(kind.isEmpty()?QString():selected_);
    page_keys_=QStringList{"properties"};
    if(!kind.isEmpty())page_keys_<<kind;
    if(kind=="video")page_keys_<<"video-dense";
    update_categories();
    preview_->clear();
    const auto audio_cover=LibraryThumbnails::audio_cover(info);
    preview_->setPixmap(audio_cover.isNull()?desktop_icon(DesktopGlyph::Files,QColor("#771719")).pixmap(48,48):audio_cover.pixmap(88,88));
    show_page(0);show();
    if(!kind.isEmpty()){
        const auto cached=lookup_?lookup_(selected_):QPixmap();
        if(!cached.isNull())preview_->setPixmap(cached.scaled(268,122,Qt::KeepAspectRatio,Qt::SmoothTransformation));
        else debounce_.start();
    }
    if(!kind.isEmpty()&&analysis_command_)analysis_debounce_.start();
}

void LibraryDetails::update_categories(){
    const auto kind=media_kind(selected_);
    for(qsizetype i=0;i<category_buttons_.size();++i){
        auto* button=category_buttons_.at(i);
        const auto key=page_keys_.value(i);
        button->setVisible(!key.isEmpty());
        button->setText(key=="properties"?"File":key=="video-dense"?"Frames":key=="precision"?"Precision":key=="color"?"Color":key=="audio"&&kind=="video"?"Audio":"Quality");
        button->setAccessibleName(title_for(key));button->setToolTip(title_for(key));
    }
    category_bar_->setVisible(page_keys_.size()>1);
}

void LibraryDetails::update_filename(){
    const QFontMetrics font(name_->font());
    const int width=qMax(20,(name_->contentsRect().width()>100?name_->contentsRect().width():this->width()-22)-2);
    QTextOption options;options.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    QTextLayout layout(full_name_,name_->font());layout.setTextOption(options);layout.beginLayout();
    auto line=layout.createLine();
    QString display=full_name_;
    if(line.isValid()){
        line.setLineWidth(width);
        const auto consumed=line.textLength();
        if(consumed<full_name_.size())display=full_name_.left(consumed)+'\n'+font.elidedText(full_name_.mid(consumed),Qt::ElideRight,width);
    }
    layout.endLayout();
    name_->setText(display);
    const int height=(display.contains('\n')?2:1)*font.lineSpacing()+2;
    if(name_->height()!=height)name_->setFixedHeight(height);
}

bool LibraryDetails::eventFilter(QObject* watched,QEvent* event){
    if(watched==name_&&(event->type()==QEvent::Resize||event->type()==QEvent::FontChange))
        QTimer::singleShot(0,this,[this]{update_filename();});
    if((watched==metrics_||watched==pages_)&&(event->type()==QEvent::Resize||event->type()==QEvent::FontChange)&&!refresh_queued_){
        if(event->type()==QEvent::FontChange)paginated_kind_.clear();
        refresh_queued_=true;
        QTimer::singleShot(0,this,[this]{refresh_queued_=false;refresh_page();});
    }
    return QFrame::eventFilter(watched,event);
}

void LibraryDetails::show_page(int index){
    if(index<0||index>=page_keys_.size())return;
    report_index_=0;paginated_kind_.clear();report_pages_.clear();
    page_number_->setProperty("index",index);
    category_buttons_.at(index)->setChecked(true);
    page_title_->setText(title_for(page_keys_.at(index)));pages_->setCurrentIndex(index==0?0:1);
    refresh_page();
    if(analysis_command_)analysis_debounce_.start();
}

void LibraryDetails::turn_page(int direction){
    refresh_page();
    const int next=report_index_+direction;
    if(next>=0&&next<report_pages_.size()){report_index_=next;refresh_page();}
}

void LibraryDetails::paginate(const QString& report){
    report_pages_.clear();
    const QFontMetrics font(metrics_->font());
    const int width=qMax(20,pages_->contentsRect().width()-6);
    const int left=qMax(8,width*57/100-5);
    const int right=qMax(8,width-width*57/100-5);
    // Reserve actual HTML cell padding, plus a conservative footer gutter.
    const int rows=qMax(1,(pages_->contentsRect().height()-8)/qMax(1,font.lineSpacing()+2));
    QTextOption options;options.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    const auto wrap=[&](const QString& text,int limit){
        QStringList parts;
        if(text.isEmpty()){parts<<QString();return parts;}
        QTextLayout layout(text,metrics_->font());layout.setTextOption(options);layout.beginLayout();
        for(;;){
            auto line=layout.createLine();if(!line.isValid())break;
            line.setLineWidth(limit);parts<<text.mid(line.textStart(),line.textLength());
        }
        layout.endLayout();return parts;
    };
    const auto escape=[](const QString& text){
        auto html=text.toHtmlEscaped();html.replace(' ',QString("&nbsp;"));html.replace('\n',QString("<br/>"));return html;
    };
    QStringList entries;
    const auto table=[&](const QStringList& lines){
        return QString("<table width='%1' cellspacing='0' cellpadding='0'>%2</table>").arg(width).arg(lines.join(QString()));
    };
    const auto fits=[&](const QString& html){
        QTextDocument document;document.setDefaultFont(metrics_->font());document.setDocumentMargin(0);
        document.setHtml(html);document.setTextWidth(width+2);
        return document.size().height()<=pages_->contentsRect().height()-5;
    };
    const auto append=[&](const QString& key,const QString& value,bool heading){
        if(heading){
            entries<<QString("<tr><td colspan='2' bgcolor='#eee8e8' style='color:#771719;font-weight:600;'>%1</td></tr>")
                .arg(escape(key));
            return;
        }
        const auto shade=entries.size()%2==0?"#ffffff":"#faf8f8";
        entries<<QString("<tr><td valign='middle' width='%1' bgcolor='%2' style='color:#655b5c;'>%3</td><td valign='middle' width='%4' bgcolor='%2' align='right' style='color:#292929;'>%5</td></tr>")
            .arg(width*57/100).arg(shade).arg(escape(key)).arg(width-width*57/100).arg(escape(value));
    };
    for(const auto& paragraph:report.split('\n')){
        const auto split=paragraph.indexOf(':');
        const auto key=split<0?paragraph:paragraph.left(split);
        const auto raw=split<0?QString():paragraph.mid(split+1).trimmed();
        const auto& value=raw;
        const auto keys=wrap(key,raw.isEmpty()?width-8:left);
        const auto values=wrap(value,right);
        const auto group_rows=qMax(keys.size(),values.size());
        if(group_rows<=qMax(1,rows-1)){
            append(keys.join('\n'),values.join('\n'),raw.isEmpty());
        }else{
            // Exceptionally long metadata still spans pages without truncation.
            for(qsizetype i=0;i+1<keys.size();++i)append(keys.at(i),QString(),raw.isEmpty());
            append(keys.value(keys.size()-1),values.value(0),raw.isEmpty());
            for(qsizetype i=1;i<values.size();++i)append(QString(),values.at(i),false);
        }
    }
    // Greedily fill each page using the real document layout instead of
    // halving an overflowing page and leaving unused space on both halves.
    for(qsizetype offset=0;offset<entries.size();){
        qsizetype low=1,high=qMin(entries.size()-offset,static_cast<qsizetype>(qMax(1,pages_->contentsRect().height()/qMax(1,font.height())+2)));
        qsizetype best=1;
        while(low<=high){
            const auto middle=low+(high-low)/2;
            if(fits(table(entries.mid(offset,middle)))){best=middle;low=middle+1;}
            else high=middle-1;
        }
        // Do not leave a section heading alone at the bottom of a page.
        if(best>1&&offset+best<entries.size()&&entries.at(offset+best-1).contains("colspan='2'"))--best;
        report_pages_<<table(entries.mid(offset,best));offset+=best;
    }
    if(report_pages_.isEmpty())report_pages_<<QString();
    report_index_=qBound(0,report_index_,static_cast<int>(report_pages_.size())-1);
}

void LibraryDetails::refresh_page(){
    const int index=page_number_->property("index").toInt();
    const auto key=page_keys_.value(index);
    if(key.isEmpty())return;
    if(key=="properties"){
        report_pages_.clear();paginated_kind_.clear();report_index_=0;
    }else{
        const auto it=results_.constFind(key);
        const bool has_result=it!=results_.cend();
        const auto status=has_result?it->status:QString();
        analysis_scope_->setText(status);analysis_scope_->setVisible(!status.isEmpty());
        const bool has_report=has_result&&!it->report.isEmpty();
        metrics_->setVisible(has_report);
        if(has_report){
            if(paginated_kind_!=key||paginated_size_!=pages_->contentsRect().size()){
                paginate(it->display_report.isEmpty()?it->report:it->display_report);
                paginated_kind_=key;paginated_size_=pages_->contentsRect().size();
            }
            metrics_->setText(report_pages_.value(report_index_));
        }else{metrics_->clear();report_pages_.clear();paginated_kind_.clear();report_index_=0;}
    }
    const int total=qMax(1,static_cast<int>(report_pages_.size()));
    page_number_->setText(QString("%1 / %2").arg(report_index_+1).arg(total));
    previous_->setEnabled(report_index_>0);
    next_->setEnabled(report_index_+1<total);
}

void LibraryDetails::set_result(const QString& kind,Result result){
    results_.insert(kind,std::move(result));
    if(page_keys_.value(page_number_->property("index").toInt())==kind){paginated_kind_.clear();report_index_=0;}
    refresh_page();
}

void LibraryDetails::schedule_analysis(){
    if(!isVisible()||selected_.isEmpty()||!analysis_command_||analysis_process_.state()!=QProcess::NotRunning||!analysis_kind_.isEmpty())return;
    auto order=page_keys_;
    if(media_kind(selected_)=="video"&&!order.contains("audio"))order<<"audio";
    // All still and sequence image evidence comes from one engine report.
    // Precision/color tabs are discovered from verified evidence, not suffix lists.
    if(media_kind(selected_)=="image"){
        order.removeAll("precision");
        order.removeAll("color");
    }
    const auto current=page_keys_.value(page_number_->property("index").toInt());
    if(order.removeOne(current))order.prepend(current);
    for(const auto& kind:order){
        if(kind=="properties"||results_.contains(kind))continue;
        const auto invocation=analysis_command_(selected_,kind);
        if(invocation.size()<2){set_result(kind,{"","Analysis runtime unavailable"});continue;}
        analysis_source_=selected_;analysis_kind_=kind;analysis_generation_=generation_;
        analysis_size_=selected_size_;analysis_mtime_=selected_mtime_;
        analysis_output_.clear();analysis_error_.clear();analysis_overflow_=false;
        set_result(kind,{"","Analyzing..."});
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
            set_result(kind,{"","File changed during analysis"});
        else if(code==0&&status==QProcess::NormalExit&&!analysis_overflow_){
            const auto doc=QJsonDocument::fromJson(analysis_output_);
            if(doc.isObject()&&doc.object().value("review_only").toBool()){
                const auto report=doc.object();
                if(media_kind(selected_)=="image"&&(kind=="image"||kind=="precision"||kind=="color")){
                    if(analysis_review::accepted(report,report.value("source_sha256").toString())){
                        // A single engine observation supplies all three
                        // tabs; do not independently decode the same raster.
                        show_analysis(selected_,"image",report);
                        show_analysis(selected_,"precision",report);
                        show_analysis(selected_,"color",report);
                    }else set_result(kind,{"","Invalid source or analysis evidence"});
                }else if(analysis_review::accepted(report,report.value("source_sha256").toString()))
                    show_analysis(selected_,kind,report);
                else set_result(kind,{"","Invalid source or analysis evidence"});
            }
            else set_result(kind,{"","Invalid analysis evidence"});
        }else{
            const auto error=QString::fromUtf8(analysis_error_).trimmed();
            if(kind=="audio"&&media_kind(selected_)=="video")qWarning().noquote()<<"Library audio:"<<error.left(240);
            if(kind=="image"||kind=="precision")qWarning().noquote()<<"Library image:"<<error.left(512);
            set_result(kind,{"",analysis_overflow_?"Analysis output exceeded limit":error.isEmpty()?"Analysis failed":error.left(240)});
        }
    }
    analysis_output_.clear();analysis_error_.clear();analysis_source_.clear();
    if(!selected_.isEmpty()&&isVisible())analysis_debounce_.start();
}

void LibraryDetails::request_preview(){
    if(!isVisible()||selected_.isEmpty()||!command_||process_.state()!=QProcess::NotRunning)return;
    const auto kind=media_kind(selected_);
    if(kind!="image"&&kind!="video"&&kind!="audio")return;
    const auto cached=lookup_?lookup_(selected_):QPixmap();
    if(!cached.isNull()){preview_->setPixmap(cached.scaled(268,122,Qt::KeepAspectRatio,Qt::SmoothTransformation));return;}
    if(busy_&&busy_(selected_)){debounce_.start();return;}
    const auto invocation=command_(selected_);
    if(invocation.size()<2){if(kind!="audio")preview_->setText("Preview unavailable");return;}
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
        if(selected_==running_)preview_->setPixmap(pixmap.scaled(268,122,Qt::KeepAspectRatio,Qt::SmoothTransformation));
    }else if(selected_==running_&&media_kind(selected_)!="audio")preview_->setText("Preview unavailable");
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
    if(selected_.isEmpty()||QFileInfo(source).canonicalFilePath()!=selected_||!result.value("review_only").toBool())return;
    if(kind=="audio"&&media_kind(selected_)=="video"){
        if(result.value("audio").toObject().isEmpty()){
            set_result(kind,{"","Invalid audio evidence"});return;
        }
        if(!page_keys_.contains(kind)){page_keys_<<kind;update_categories();}
    }
    if((kind=="precision"||kind=="color")&&media_kind(selected_)=="image"){
        const bool provided=kind=="precision"?analysis_review::native_available(result):analysis_review::color_available(result);
        if(!provided){set_result(kind,{"","Requested evidence unavailable"});return;}
        if(!page_keys_.contains(kind)){page_keys_<<kind;update_categories();}
    }
    if(!page_keys_.contains(kind))return;
    // Preserve exact values separately from the concise semantic display.
    // The complete JSON object remains available through the evidence menu.
    QString report;
    const auto label=[](QString key){
        if(key=="natural_statistics")return QString("Local luminance statistics");
        key.replace('_',' ');
        if(!key.isEmpty())key[0]=key.at(0).toUpper();
        return key;
    };
    std::function<void(const QString&,const QJsonValue&,int)> append;
    append=[&](const QString& key,const QJsonValue& value,int depth){
        const auto prefix=QString(qMin(depth,4)*2,QChar(' '))+key+":";
        report+=prefix;
        if(depth<8&&value.isObject()&&!value.toObject().isEmpty()){
            report+='\n';const auto object=value.toObject();
            for(auto it=object.begin();it!=object.end();++it)append(label(it.key()),it.value(),depth+1);
        }else if(depth<8&&value.isArray()&&!value.toArray().isEmpty()){
            report+='\n';const auto array=value.toArray();
            if(key=="Local luminance statistics"&&array.size()==6){
                // Same order and normalization as natural_statistics.hpp.
                static const QStringList names{
                    "Variance (32 px, /8)","Kurtosis (32 px, /32)","Neighbor correlation (32 px, mapped)",
                    "Variance (16 px, /8)","Kurtosis (16 px, /32)","Neighbor correlation (16 px, mapped)"};
                for(qsizetype i=0;i<array.size();++i)append(names.at(i),array.at(i),depth+1);
            }else if(key=="Quality pyramid"){
                for(qsizetype i=0;i<array.size();++i){
                    const auto factor=array.at(i).toObject().value("factor").toInt();
                    append(factor>0?QString("Downsample x%1").arg(factor):QString("Scale %1").arg(i+1),array.at(i),depth+1);
                }
            }else if(key=="Channels"||key=="Correlation"||key=="Sample statistics"){
                for(qsizetype i=0;i<array.size();++i)append(QString("Channel %1").arg(i+1),array.at(i),depth+1);
            }else{
                for(qsizetype i=0;i<array.size();++i)append(QString("[%1]").arg(i+1),array.at(i),depth+1);
            }
        }else{
            const auto encoded=QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
            const auto exact=QString::fromUtf8(encoded.mid(1,encoded.size()-2));
            report+=' ';report+=exact;report+='\n';
        }
    };
    // Filter the dedicated tabs by their actual evidence domain.
    QJsonObject section=result;
    if(kind=="precision"||kind=="color"){
        const QStringList common{"source_sha256","complete","quality_scope","width","height","sample_domain"};
        const QStringList specific=kind=="precision"?QStringList{"native_precision","native_layout_sha256","channels","parts","visual_projection_complete","visual_projection_error"}:
            QStringList{"color_managed","color_policy","quality_precision","alpha_evidence","frames","parts","visual_projections","visual_projection_complete"};
        section={};
        for(const auto& key:common+specific)if(result.contains(key))section.insert(key,result.value(key));
    }
    for(const auto& key:{QString("width"),QString("height")})if(section.contains(key))append(label(key),section.value(key),0);
    for(auto it=section.begin();it!=section.end();++it)if(it.key()!="width"&&it.key()!="height")append(label(it.key()),it.value(),0);
    if(report.endsWith('\n'))report.chop(1);
    auto display_section=section;
    if(kind=="image"){
        // Avoid repeating verified dedicated precision/color evidence in Quality.
        if(analysis_review::native_available(result)){
            display_section.remove("native_precision");
            display_section.remove("native_layout_sha256");
            if(result.value("quality_scope").toString()=="all_exr_parts_levels_channels")
                display_section.remove("channels");
        }
        if(analysis_review::color_available(result))display_section.remove("alpha_evidence");
    }
    set_result(kind,{std::move(report),QString(),library_report_format::display(display_section,kind),
        QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Indented))});
}
void LibraryDetails::show_analysis_error(const QString& source,const QString& error){
    if(selected_.isEmpty()||QFileInfo(source).canonicalFilePath()!=selected_)return;
    const auto key=page_keys_.value(page_number_->property("index").toInt());
    if(key!="properties"&&!key.isEmpty())set_result(key,{"",error.left(240)});
}
