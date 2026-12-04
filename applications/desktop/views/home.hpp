#pragma once
#include <QtWidgets>
#include <QProcess>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>

class HomePage final : public QWidget{
    QProcess task_;
    QTimer timeout_,access_monitor_;
    QVBoxLayout* devices_layout_{};
    QLabel* summary_{};
    QLabel* scan_status_{};
    QPushButton *scan_{},*refresh_{},*cancel_{};
    QJsonArray devices_;
    QJsonObject scan_result_;
    QStringList approved_;
    QString mode_,scan_generation_,scan_run_;
    QByteArray request_,output_;
    bool stop_scan();
    bool discarded_{};
    void launch(const QString& mode,const QStringList& arguments);
    void render();
    void finish(bool success);
public:
    explicit HomePage(QWidget* parent=nullptr);
    ~HomePage() override;
    void refresh();
    void configure(bool first=false);
    void first_launch();
    static bool access_dialog_self_test();
    void scan();
    void revoke();
    bool busy()const;
};
