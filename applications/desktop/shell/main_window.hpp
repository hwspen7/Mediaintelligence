#pragma once
#include <QtWidgets>
#include <QtSql>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QElapsedTimer>
#include <QTemporaryDir>
#include <QProcess>
#include <QRegularExpression>
#include <QDir>
#include <QFileInfo>
#include <QCryptographicHash>
#include <QImage>
#include <QImageReader>
#include <QPixmap>
#include <QPropertyAnimation>
#include <QVariantAnimation>
#include <QLocale>
#include <QUuid>
#include <QTimer>
#include <QCloseEvent>
#include <functional>
#include <QThread>
#include <QPointer>
#include <memory>
#include <algorithm>
#include <utility>
#include "../components/icons.hpp"
#include "../components/match_chart.hpp"
#include "../views/library.hpp"
#include "../views/home.hpp"

class Window final : public QMainWindow {
    QWidget* panel_=new QWidget;
    QLineEdit *python_=new QLineEdit,*repo_=new QLineEdit,*bin_=new QLineEdit,
        *workspace_=new QLineEdit,*library_=new QLineEdit,*model_=new QLineEdit,
        *sha_=new QLineEdit,*quarantine_=new QLineEdit,*count_=new QLineEdit("0"),
        *tip_=new QLineEdit(QString(64,'0'));
    QComboBox* model_dimensions_=new QComboBox;
    QTreeWidget* groups_=new QTreeWidget;
    QPlainTextEdit* log_=new QPlainTextEdit;
    QProcess process_;
    bool semantic_running_=false,semantic_cancel_requested_=false,semantic_close_pending_=false;
    bool semantic_timeout_=false,semantic_retried_cpu_=false;
    void* semantic_job_=nullptr;
    QString semantic_staging_;
    QPushButton* semantic_cancel_=nullptr;
    void cancel_semantic_job();
    void release_semantic_job();
    void complete_semantic_close();
    QProcess* semantic_process_=nullptr;
    QThread* semantic_validation_=nullptr;
    QLabel* semantic_activity_=new QLabel;
    QElapsedTimer semantic_clock_;
    QTimer semantic_timer_;
    QString semantic_source_,semantic_status_,semantic_stage_,semantic_actual_device_;
    qint64 semantic_done_=0,semantic_total_=-1;
    QByteArray semantic_output_,semantic_stderr_,semantic_line_;
    bool semantic_output_overflow_=false;
    void update_semantic_activity();
    void finish_semantic_job(const QString& status,const QJsonObject& result={});
    void start_semantic_job(const QString& program,const QStringList& arguments,const QString& source,const QString& database,const QString& sha);
    void read_semantic_progress(const QByteArray& bytes);
    bool block_semantic_mutation();
    QByteArray output_;
    QString database_,review_root_;
    qint64 page_offset_{};
    static constexpr int page_size_=200;
    QPushButton *previous_=new QPushButton("Previous"),*next_=new QPushButton("Next");
    QLabel* page_label_=new QLabel;
    std::function<void(const QByteArray&)> completed_;
    std::function<void(const QString&)> failed_;
    QString task_error_;
    QString task_stage_;
    qint64 task_progress_done_=-1,task_progress_total_=-1;
    QByteArray task_stderr_line_;
    void read_task_diagnostics(const QByteArray& bytes);
    bool output_overflow_{};
    QElapsedTimer task_clock_;
    QTimer task_timer_;
    QLabel* task_state_=new QLabel;
    QStackedWidget* settings_pages_=nullptr;
    QList<QLabel*> dashboard_values_;
    MatchChart* dashboard_chart_=nullptr;
    QLabel* dashboard_source_=nullptr;
    QVariantAnimation* dashboard_animation_=nullptr;
    QListWidget* overview_queue_=new QListWidget;
    QComboBox* overview_filter_=new QComboBox;
    QToolButton* maximize_button_=nullptr;
    QLabel* selected_title_=new QLabel("No review open");
    QLabel* selected_candidate_=new QLabel;
    QLabel* selected_keeper_=new QLabel;
    QLabel* selected_hash_=new QLabel;
    QPushButton* overview_compare_=new QPushButton("Compare");
    QPushButton* overview_archive_=new QPushButton("Review archive");
    QPushButton* overview_previous_=new QPushButton("Previous");
    QPushButton* overview_next_=new QPushButton("Next");

    QStackedWidget* pages_=nullptr;
    LibraryView* library_view_=nullptr;
    HomePage* home_=nullptr;
    static constexpr int scan_page_index_=8;
    int scan_kind_=0;
    bool use_current_path_=false,scan_active_=false;
    bool scan_cancel_requested_=false,scan_close_pending_=false;
    void* scan_job_=nullptr;
    QString scan_partial_file_;
    void cancel_scan();
    void complete_scan_close();
    void release_scan_job();
    QString scan_source_,scan_database_,scan_result_source_;
    QLabel *scan_title_=nullptr,*scan_path_=nullptr,*scan_status_=nullptr;
    QComboBox* scan_mode_=nullptr,*scan_category_=nullptr;
    QPushButton *scan_start_=nullptr,*scan_cancel_=nullptr,*scan_results_=nullptr;
    QProgressBar* scan_progress_=nullptr;
    QTreeWidget* scan_evidence_=nullptr;
    QLabel *scan_result_heading_=nullptr,*scan_result_caption_=nullptr;
    QHBoxLayout* scan_metrics_=nullptr;
    QVBoxLayout* scan_distribution_=nullptr;
    QWidget* scan_distribution_panel_=nullptr;
    QPushButton *scan_export_=nullptr,*scan_previous_=nullptr,*scan_next_=nullptr;
    QLabel* scan_page_label_=nullptr;
    void change_scan_page(int delta);
    void change_scan_category(const QString& category);
    QJsonObject scan_reports_[4];
    void render_scan_report();
    void scan_problem(const QString& title,const QString& message);
    bool similarity_options(bool advanced,QStringList& options,QString& error)const;
    QThread* scan_worker_=nullptr;
    QList<QPointer<QToolButton>> scan_disabled_commands_;
    // Each ribbon workspace has its own source, options and result surface.
    static constexpr int first_service_page_=9;
    enum ServiceKind {CompareService,ImageService,VideoService,AudioService,ArchiveService,RenameService,RecoveryService,ServiceCount};
    struct ServiceView {
        QLabel *heading=nullptr,*scope=nullptr,*status=nullptr,*summary=nullptr;
        QComboBox* operation=nullptr;
        QLineEdit *source=nullptr,*reference=nullptr,*parameter=nullptr;
        QPlainTextEdit* files=nullptr;
        QPushButton *run=nullptr,*approve=nullptr;
        QTabWidget* results=nullptr;
        std::function<void()> approval;
        QString root,scopeKey;
        QStringList librarySelection;
        QListView* mediaFiles=nullptr;
        QLineEdit* mediaFilter=nullptr;
    };
    ServiceView services_[ServiceCount];
    int analysis_kind_=ImageService;
    bool service_active_=false;
    int service_owner_=-1;
    void build_services();
    void select_service(int kind);
    void configure_service(int kind);
    void sync_service_input(int kind);
    void sync_analysis_fields(int kind);
    void refresh_service_controls();
    void service_status(int kind,const QString& message);
    void service_report(int kind,const QJsonObject& report);
    void service_run(int kind);
    void service_start(int kind,const QString& program,const QStringList& arguments,std::function<void(const QByteArray&)> done,const QString& stdout_file={});
    void build_advanced_form(int medium,const QString& root);
    void service_workspace(int kind,const QString& root,std::function<void()> done);
    void service_approve(int kind,const QString& title,const QString& text,std::function<void()> apply);
    void open_current_review();
    void build_scan();
    void update_scan_path();
    void select_scan_kind(int kind);
    void begin_scan();
    void finish_scan(const QString& status);
    void refresh_scan_controls();
    void validate_scan_report(std::function<QJsonObject()> validate);
    void show_scan_evidence(const QJsonObject& result);
    QString scan_root()const;

    void build_library();
    void choose_library_source();
    void refresh_library_index();
    QPushButton* required_control(const QString& key) const;
    QVBoxLayout* create_page(const QString& name,const QString& key,DesktopGlyph glyph);
    static QGridLayout* create_section(QVBoxLayout* column,const QString& name);
    static QPushButton* create_action_button(QGridLayout* grid,const QString& label,const QString& key,int row,int col);
    static QVBoxLayout* create_surface(QVBoxLayout* parent_layout,const QString& name);
    static void mark_primary(QPushButton* button);
    void build_overview();
    void build_review();
    void build_image();
    void build_audio();
    void build_file_operations();
    void build_settings();
    void show_diagnostics();
    void connect_navigation(QListWidget* folders,QLabel* folder_title);
    void build_ribbon(QHBoxLayout* ribbon_layout);
    void bind_tasks();
    void bind_library_actions();
    void configure_default_runtime();
    void ensure_scan_environment(std::function<void()> continuation);
    void inspect_read_only_inventory();
    QString semantic_runtime()const;
    QString semantic_script()const;
    QString semantic_bundle()const;
    QString semantic_manifest()const;
    QString semantic_manifest_digest()const;
    QString semantic_device()const;
    void update_semantic_settings();
    void prepare_semantic_model(std::function<void()> continuation={});
    void verify_semantic_configuration();
    void run_semantic_classification();
    void inspect_semantic_classification();
    void show_semantic_classification(const QString& database);
    void inspect_engine_settings();
    void export_native_evidence(int medium,const QString& requested={},const QString& supplied_source={},int supplied_channel=0);
    void inspect_exact_duplicates();
    void scan_library(bool advanced);
    void scan_audio_library(bool advanced);
    void inspect_native_audio_library();
    void refresh_native_index(bool rebuild);
    bool review_runtime()const;
    void inspect_storage();
    void inspect_format_capabilities();
    void verify_model_identity();
    void reconcile_history(bool enroll);
    void bind_media_actions();
    void bind_transaction_actions();
    void update_overview_detail();
    void refresh_overview_rows();
    void clear_dashboard();
    void refresh_dashboard();
    static QString path(QLineEdit* e);
    QString exe(const QString& name)const;
    void append(const QString& value);
    void field(QFormLayout* form,const QString& title,QLineEdit* edit,bool directory);
    bool config()const;
    void start(const QString& program,const QStringList& args,std::function<void(const QByteArray&)> done,
        std::function<void(const QString&)> failed={},const QString& stdout_file={});
    static QJsonObject json(const QByteArray& bytes);
    void load_groups();
    static bool audio_page(const QString& database,const QString& library,qint64 offset,
        QList<QStringList>& rows,bool& more,QString& error);
    static QString evidence_hash(const QString& path,qint64 limit=512ll*1024*1024);
    void show_image_maps(const QString& directory,const QString& expected);
    void show_spectral_report(const QString& directory,const QString& expected);
    void show_audio_database(const QString& database);
    void invalidate_review();
    static bool is_video(const QString& source);
    QStringList worker_args(const QString& source)const;
    void inspect_quality(bool video);
    void inspect_native_report(QString source,QString expected={},bool audio=false,bool all_frames=false);
    void inspect_sequence(bool semantic);
    struct MatchRow {QString kind,left,right;double score{};QJsonObject evidence;};
    static bool match_page(const QString& database,const QString& library,qint64 offset,QList<MatchRow>& rows,bool& more,QString& error);
    void show_matches();
    void inspect_video_contact(const QString& selected=QString(),int first=0);
    void open_advanced_analysis(int medium);
    void analyze_library_file(const QString& source,const QString& kind);
    void inspect_image_maps(const QString& selected=QString());
    void preview_one(const QString& source,const QString& expected,std::function<void(QImage)> done);
    void show_pair(const QImage& source,const QImage& keeper);
    bool anchor()const;
    void update_anchor(const QByteArray& bytes);
public:
    Window();
    bool self_test();
    bool business_self_test();
    bool thumbnail_self_test();
protected:
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;
#ifdef Q_OS_WIN
    bool nativeEvent(const QByteArray& event_type,void* message,qintptr* result) override;
#endif
    void closeEvent(QCloseEvent* event) override;
};
