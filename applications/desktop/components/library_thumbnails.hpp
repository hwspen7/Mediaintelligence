#pragma once
#include <QStyledItemDelegate>
#include <QCache>
#include <QPixmap>
#include <QProcess>
#include <QTimer>
#include <QQueue>
#include <QSet>
#include <QImage>
#include <QPersistentModelIndex>
#include <QVariantAnimation>
#include <QStringList>
#include <QByteArray>
#include <functional>

class QListView;
class QAbstractItemView;
class QFileInfo;
class QFileSystemModel;

// Visible-item requests only. The existing isolated native preview contract
// supplies bounded RGB evidence; never decode source files in the GUI.
class LibraryThumbnails final : public QStyledItemDelegate {
public:
    using Command=std::function<QStringList(const QString&)>;
    using Allow=std::function<bool(const QString&)>;
    LibraryThumbnails(QListView* view,QFileSystemModel* model);
    ~LibraryThumbnails() override;
    void configure(Command command,Allow allow);
    void reset();
    void set_active(bool active);
    void set_visible_view(QAbstractItemView* view);
    QPixmap visible_thumbnail(const QModelIndex& index) const;
    static QImage parse_preview(const QByteArray& bytes);
    bool has_thumbnail(const QString& source)const;
    QPixmap thumbnail(const QString& source)const;
    void remember(const QString& source,const QPixmap& pixmap);
    bool in_flight(const QString& source)const{return running_.path==source&&!running_.key.isEmpty();}
    void reserve(const QString& source){priority_source_=source;}
    QSize sizeHint(const QStyleOptionViewItem& option,const QModelIndex& index)const override;
    void paint(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& index) const override;
protected:
    bool eventFilter(QObject* watched,QEvent* event) override;
private:
    void set_hover(const QModelIndex& index);
    QPersistentModelIndex hover_,previous_hover_,pressed_;
    QVariantAnimation hover_animation_;
    qreal hover_progress_{1.0};
    struct Request {QString path,key;};
    static QString identity(const QString& path);
    static QString cached_identity(const QFileInfo& info);
    void repaint_file(const QString& source);
    void enqueue(const QString& path,const QString& key);
    void pump();
    void finish(int code,QProcess::ExitStatus status);
    QListView* view_;
    QAbstractItemView* visible_view_;
    QFileSystemModel* model_;
    Command command_;
    Allow allow_;
    mutable QCache<QString,QPixmap> cache_{32*1024*1024};
    QQueue<Request> queue_;
    QSet<QString> pending_;
    Request running_;
    QString priority_source_;
    QProcess process_;
    QTimer dispatch_,deadline_;
    QByteArray output_;
    bool active_{},overflow_{},discard_{};
};

// A separate read-only delegate for the details table; both views share one
// thumbnail cache and one bounded decode queue, not two worker processes.
class LibraryDetailsRows final : public QStyledItemDelegate {
public:
    LibraryDetailsRows(QAbstractItemView* view,LibraryThumbnails* thumbnails);
    QSize sizeHint(const QStyleOptionViewItem& option,const QModelIndex& index)const override;
    void paint(QPainter* painter,const QStyleOptionViewItem& option,const QModelIndex& index)const override;
private:
    LibraryThumbnails* thumbnails_;
};
