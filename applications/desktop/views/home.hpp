#pragma once
#include <QtWidgets>
#include <QProcess>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>
#include <functional>
#include <utility>
#include <memory>
#include "../services/dashboard_scan_stream.hpp"

namespace dashboard_evidence_qt {class Controller;struct State;}
class HomePage final : public QWidget{
    QProcess task_;
    QTimer timeout_,access_monitor_,device_monitor_,startup_scan_,rescan_;
    QVBoxLayout* devices_layout_{};
    QLabel* heading_{};
    QLabel* scan_status_{};
    QPushButton* cancel_{};
    bool scans_paused_{},automatic_cycle_{},automatic_started_{};
    QButtonGroup* sections_{};int dashboard_section_{};
    std::unique_ptr<dashboard_evidence_qt::Controller> deep_;
    std::unique_ptr<dashboard_evidence_qt::State> deep_state_;
    QString deep_generation_;quint64 deep_serial_{};
    void select_dashboard_section(int section);
    void start_deep();
    void clear_deep(bool purge);
    void update_deep_controls();
    void finish_automatic_cycle();
    QJsonArray devices_;
    QJsonObject scan_result_;
    QString selected_volume_;
    int volume_page_{};
    int size_family_{};
    bool size_by_count_{};
    static constexpr int volumes_per_page=5;
    QString last_scan_time_;
    qint64 exact_groups_=-1,review_candidates_=-1,review_candidate_bytes_=-1;
    std::function<void()> navigation_changed_,open_library_,open_review_,open_access_;
    std::function<void(const QString&)> open_directory_;
    void open_approved_directory(const QString& path);
    void clear_scan_results();
    void show_large_files();
    QStringList approved_,scan_requested_roots_;
    dashboard_scan_stream::Lines scan_lines_;
    bool validate_scan_report(const QJsonObject& report) const;
    QPointer<QWidget> access_panel_;
    QString mode_,scan_generation_,scan_run_;
    QByteArray request_,output_;
    bool stop_scan();
    void queue_automatic_scan();
    void scan_authorized(bool automatic);
    bool discarded_{};
    void launch(const QString& mode,const QStringList& arguments);
    void render();
    void finish(bool success);
    void save_access(const QStringList& selected,bool automatic);
public:
    explicit HomePage(QWidget* parent=nullptr);
    ~HomePage() override;
    void refresh();
    void configure(bool first=false);
    QWidget* create_access_panel(QWidget* parent=nullptr);
    void first_launch();
    static bool access_dialog_self_test();
    static bool storage_dashboard_self_test();
    bool volume_utilization_e2e();
#ifdef MEDIA_DASHBOARD_QUALIFICATION
    bool metadata_dashboard_e2e(const QString& name);
#endif
    QJsonArray volumes()const{return devices_;}
    QString selected_volume()const{return selected_volume_;}
    void select_volume(const QString& root);
    void bind_navigation(std::function<void()> callback){navigation_changed_=std::move(callback);}
    void bind_actions(std::function<void()> library,std::function<void()> review,std::function<void()> access);
    void bind_directory(std::function<void(const QString&)> callback){open_directory_=std::move(callback);}
    void set_review_summary(qint64 exact_groups,qint64 candidates=-1,qint64 candidate_bytes=-1);
    void scan();
    void revoke();
    bool busy()const;
};
