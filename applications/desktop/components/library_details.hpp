#pragma once
#include <QFrame>
#include <QProcess>
#include <QTimer>
#include <QByteArray>
#include <QStringList>
#include <functional>

class QLabel;
class QPushButton;
class QJsonObject;
class QTextEdit;

class LibraryDetails final : public QFrame {
public:
    using PreviewCommand=std::function<QStringList(const QString&)>;
    using AnalysisAction=std::function<void(const QString&,const QString&)>;
    explicit LibraryDetails(QWidget* parent=nullptr);
    ~LibraryDetails() override;
    void set_preview_command(PreviewCommand command);
    void set_analysis_action(AnalysisAction action);
    void show_analysis(const QString& source,const QString& kind,const QJsonObject& result);
    void show_analysis_error(const QString& source,const QString& error);
    static QString media_kind(const QString& source);
    void select_file(const QString& source);
    void clear();
private:
    void request_preview();
    void finish_preview(int exit_code,QProcess::ExitStatus status);
    QLabel *preview_=nullptr,*type_=nullptr,*size_=nullptr,*modified_=nullptr;
    QTextEdit *name_=nullptr,*path_=nullptr;
    QPushButton *quality_=nullptr,*advanced_=nullptr,*audio_=nullptr;
    QWidget* analysis_panel_=nullptr;
    QLabel* metrics_=nullptr;
    QPushButton* report_=nullptr;
    QString report_text_;
    QLabel* analysis_scope_=nullptr;
    AnalysisAction analysis_action_;
    QString selected_,running_;
    qint64 running_size_{};
    qint64 running_mtime_{};
    QByteArray output_;
    bool overflow_{};
    QProcess process_;
    QTimer debounce_,deadline_;
    PreviewCommand command_;
};
