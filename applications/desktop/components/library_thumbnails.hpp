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
#include <memory>
#include <vector>
#include <QHash>
#include <QElapsedTimer>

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
    static QIcon audio_cover(const QFileInfo& info);
    bool has_thumbnail(const QString& source)const;
    QPixmap thumbnail(const QString& source)const;
    void remember(const QString& source,const QPixmap& pixmap);
    bool in_flight(const QString& source)const;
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
    struct Lane {
        QProcess process;
        QTimer deadline;
        Request running;
        QByteArray output,request;
        bool discard{},failed{};
        unsigned completed{};
    };
    static QString identity(const QString& path);
    static QString cached_identity(const QFileInfo& info);
    void repaint_file(const QString& source);
    void enqueue(const QString& path,const QString& key);
    void pump();
    void create_lane();
    void finish(Lane& lane,const QByteArray& response,bool success);
    void drain(Lane& lane);
    void clear_requests(bool discard);
    bool visible(const Request& request,bool margin=false)const;
    int parallelism()const;
    void refresh_storage_profile();
    void cancel(Lane& lane);
    QListView* view_;
    QAbstractItemView* visible_view_;
    QFileSystemModel* model_;
    Command command_;
    Allow allow_;
    mutable QCache<QString,QPixmap> cache_{256*1024*1024};
    QQueue<Request> queue_;
    QSet<QString> pending_;
    QString priority_source_;
    std::vector<std::unique_ptr<Lane>> lanes_;
    QHash<QString,qint64> retry_after_;
    QElapsedTimer clock_;
    QTimer dispatch_,prefetch_,storage_deadline_,retry_timer_;
    QProcess storage_probe_;
    QString storage_root_;
    int storage_limit_{2};
    bool active_{};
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
