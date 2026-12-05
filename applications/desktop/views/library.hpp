#pragma once
#include <QWidget>
#include <QString>
#include <QStringList>
#include <QModelIndex>
#include "../components/library_details.hpp"

class QFileSystemModel;
class QSortFilterProxyModel;
class LibraryCatalog;
class QTimer;
class QAbstractItemModel;
class QTreeView;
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
    void browse_disks(const QStringList& roots,bool refresh=false);
    void select_disk(const QString& root);
    bool automatic_mode()const noexcept{return automatic_;}
    QString disk_scope()const{return disk_scope_;}
    bool allows_source(const QString& source)const;
    bool discovery_running()const;
    void select_file(const QString& source);
    void set_preview_command(LibraryDetails::PreviewCommand command);
    QWidget* footer() const noexcept {return footer_;}
    void select_mode(Mode mode);
    void set_indexed_location(const QString& root,const QString& count);
    Mode mode() const noexcept { return mode_; }
    static QStringList patterns(Mode mode);
    static bool matches_media(const QString& filename,Mode mode,const QString& extension={});
    static bool within_root(const QString& root,const QString& candidate);
private:
    void apply_filters();
    void use_model(QAbstractItemModel* model);
    void navigate(const QString& path);
    void update_selection();
    void focus_pending_file();
    void clear_selection();
    void update_grid();
    bool eventFilter(QObject* watched,QEvent* event) override;
    QFileSystemModel* model_=nullptr;
    QSortFilterProxyModel* proxy_=nullptr;
    LibraryCatalog* catalog_=nullptr;
    QSortFilterProxyModel* catalog_proxy_=nullptr;
    bool automatic_{};
    QString disk_scope_;
    int sort_column_{};
    Qt::SortOrder sort_order_=Qt::AscendingOrder;
    QTimer* discovery_status_=nullptr;
    QTreeView* tree_=nullptr;
    QListView* items_=nullptr;
    QItemSelectionModel* selection_=nullptr;
    QWidget* footer_=nullptr;
    RibbonButton *arrangement_=nullptr,*sort_=nullptr;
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
    Mode mode_=Mode::All;
};
