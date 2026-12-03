#pragma once
#include <QFrame>
#include <QProcess>
#include <QTimer>
#include <QByteArray>
#include <QStringList>
#include <functional>

class QLabel;

class LibraryDetails final : public QFrame {
public:
    using PreviewCommand=std::function<QStringList(const QString&)>;
    explicit LibraryDetails(QWidget* parent=nullptr);
    ~LibraryDetails() override;
    void set_preview_command(PreviewCommand command);
    void select_file(const QString& source);
    void clear();
private:
    void request_preview();
    void finish_preview(int exit_code,QProcess::ExitStatus status);
    QLabel *preview_=nullptr,*name_=nullptr,*type_=nullptr,*size_=nullptr,*path_=nullptr,*modified_=nullptr;
    QString selected_,running_;
    qint64 running_size_{};
    qint64 running_mtime_{};
    QByteArray output_;
    bool overflow_{};
    QProcess process_;
    QTimer debounce_,deadline_;
    PreviewCommand command_;
};
