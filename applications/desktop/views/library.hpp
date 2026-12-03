#pragma once
#include <QWidget>
#include <QString>
#include <QStringList>

class QFileSystemModel;
class QTreeView;
class QLabel;
class QComboBox;
class QPushButton;
class QStackedWidget;

// Read-only filesystem browser. No media decoding or file mutation.
class LibraryView final : public QWidget {
public:
    enum class Mode { All, Images, Videos, Audio, Folders, Indexed, FileTypes };
    explicit LibraryView(QWidget* parent=nullptr);
    void set_library(const QString& path);
    void select_mode(Mode mode);
    void set_indexed_location(const QString& root,const QString& count);
    Mode mode() const noexcept { return mode_; }
    static QStringList patterns(Mode mode);
    static bool within_root(const QString& root,const QString& candidate);
private:
    void apply_filters();
    void navigate(const QString& path);
    QFileSystemModel* model_=nullptr;
    QTreeView* tree_=nullptr;
    QLabel* location_=nullptr;
    QLabel* index_location_=nullptr;
    QLabel* index_count_=nullptr;
    QComboBox* types_=nullptr;
    QPushButton* up_=nullptr;
    QStackedWidget* content_=nullptr;
    QString root_,current_;
    Mode mode_=Mode::All;
};
