#pragma once
#include <QFrame>
#include <QProcess>
#include <QTimer>
#include <QByteArray>
#include <QStringList>
#include <QHash>
#include <QPixmap>
#include <functional>

class QLabel;
class QPushButton;
class QJsonObject;
class QTextEdit;
class QStackedWidget;

class LibraryDetails final : public QFrame {
public:
    using PreviewCommand=std::function<QStringList(const QString&)>;
    using AnalysisCommand=std::function<QStringList(const QString&,const QString&)>;
    using PreviewLookup=std::function<QPixmap(const QString&)>;
    using PreviewStore=std::function<void(const QString&,const QPixmap&)>;
    using PreviewBusy=std::function<bool(const QString&)>;
    using PreviewReserve=std::function<void(const QString&)>;
    explicit LibraryDetails(QWidget* parent=nullptr);
    ~LibraryDetails() override;
    void set_preview_command(PreviewCommand command);
    void set_preview_cache(PreviewLookup lookup,PreviewStore store,PreviewBusy busy,PreviewReserve reserve);
    void set_analysis_command(AnalysisCommand command);
    void show_analysis(const QString& source,const QString& kind,const QJsonObject& result);
    void show_analysis_error(const QString& source,const QString& error);
    static QString media_kind(const QString& source);
    void select_file(const QString& source);
    void clear();
    int page_count()const noexcept{return static_cast<int>(page_keys_.size());}
    QString exact_report() const;
    QString raw_report() const;
protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    bool eventFilter(QObject* watched,QEvent* event) override;
private:
    struct Result{QString report,status;QString display_report{},raw_json{};};
    void request_preview();
    void finish_preview(int exit_code,QProcess::ExitStatus status);
    void schedule_analysis();
    void finish_analysis(int code,QProcess::ExitStatus status);
    void show_page(int index);
    void update_categories();
    void update_filename();
    void turn_page(int direction);
    void refresh_page();
    void paginate(const QString& report);
    void set_result(const QString& kind,Result result);
    QLabel *preview_=nullptr,*type_=nullptr,*size_=nullptr,*modified_=nullptr;
    QLabel* name_=nullptr;
    QTextEdit* path_=nullptr;
    QString full_name_;
    QStackedWidget* pages_=nullptr;
    QLabel *page_title_=nullptr,*page_number_=nullptr,*metrics_=nullptr,*analysis_scope_=nullptr;
    QPushButton *previous_=nullptr,*next_=nullptr;
    QList<QPushButton*> category_buttons_;
    QWidget* category_bar_=nullptr;
    QStringList report_pages_;
    QString paginated_kind_;
    QSize paginated_size_;
    int report_index_=0;
    bool refresh_queued_=false;
    QStringList page_keys_;
    QHash<QString,Result> results_;
    AnalysisCommand analysis_command_;
    PreviewLookup lookup_;
    PreviewStore store_;
    PreviewBusy busy_;
    PreviewReserve reserve_;
    QString selected_,running_;
    qint64 running_size_{},running_mtime_{};
    qint64 selected_size_{},selected_mtime_{};
    quint64 generation_{},analysis_generation_{};
    QString analysis_source_,analysis_kind_;
    qint64 analysis_size_{},analysis_mtime_{};
    QByteArray output_,analysis_output_,analysis_error_;
    bool overflow_{},analysis_overflow_{};
    QProcess process_,analysis_process_;
    QTimer debounce_,deadline_,analysis_debounce_;
    PreviewCommand command_;
};
