#pragma once
#include <QWidget>
#include <QString>
#include <QStringList>
#include <QModelIndex>
#include <functional>
#include <utility>
#include "../components/library_details.hpp"

class QFileSystemModel;
class QSortFilterProxyModel;
class QTreeView;
class QToolButton;
class QListView;
class QItemSelectionModel;
class QLabel;
class QComboBox;
class QPushButton;
class QStackedWidget;
class RibbonButton;
class LibraryThumbnails;

// Read-only filesystem browser. No media decoding or file mutation.
class LibraryView final : public QWidget {
public:
    enum class Mode { All, Images, Videos, Audio, Folders, Indexed, FileTypes };
    explicit LibraryView(QWidget* parent=nullptr);
    void set_library(const QString& path);
    void select_file(const QString& source);
    void set_preview_command(LibraryDetails::PreviewCommand command);
    QWidget* footer() const noexcept {return footer_;}
    void select_mode(Mode mode);
    void set_indexed_location(const QString& root,const QString& count);
    Mode mode() const noexcept { return mode_; }
    QStringList selected_files() const;
    QString analysis_scope_key() const;
    QString analysis_scope_label() const;
    bool analysis_matches(const QString& source,Mode required,bool compare=false) const;
    void bind_analysis_files(QListView* view,Mode required,bool compare) const;
    void highlight_analysis_files(QListView* view,const QStringList& files) const;
    QString current_directory() const {return mode_==Mode::Indexed?QString():current_;}
    void bind_path_change(std::function<void()> callback){path_changed_=std::move(callback);}

    static QStringList patterns(Mode mode);
    static bool matches_media(const QString& filename,Mode mode,const QString& extension={});
    static bool within_root(const QString& root,const QString& candidate);
private:
    void apply_filters();
    void navigate(const QString& path);
    void update_selection();
    void focus_pending_file();
    void clear_selection();
    void update_grid();
    void schedule_grid_update();
    bool grid_update_pending_=false;
    bool eventFilter(QObject* watched,QEvent* event) override;
    QFileSystemModel* model_=nullptr;
    QSortFilterProxyModel* proxy_=nullptr;
    QTreeView* tree_=nullptr;
    QListView* items_=nullptr;
    QItemSelectionModel* selection_=nullptr;
    QWidget* footer_=nullptr;
    RibbonButton *arrangement_=nullptr,*sort_=nullptr;
    QToolButton* up_=nullptr;
    LibraryThumbnails* thumbnails_=nullptr;
    bool thumbnail_view_=true;
    LibraryDetails* details_=nullptr;
    QLabel* location_=nullptr;
    QLabel* index_location_=nullptr;
    QLabel* index_count_=nullptr;
    QComboBox* types_=nullptr;
    QWidget* type_bar_=nullptr;
    QStackedWidget* content_=nullptr;
    QString root_,current_,pending_file_;
    std::function<void()> path_changed_;
    Mode mode_=Mode::All;
};
