#pragma once

#include "NetworkTask.h"

#include <QDeadlineTimer>
#include <QFileInfo>
#include <QList>
#include <QKeySequence>
#include <QPointer>
#include <QQueue>
#include <QSet>
#include <QStringList>
#include <QWidget>
#include <memory>
#include <optional>

class ZipBrowser;
struct ZipSource;
struct RenamedItems;

class QFileSystemModel;
class QAbstractItemModel;
struct DirectoryStats;
enum class ScanLinks;
struct DirectorySnapshot;
template <typename T> class QFutureWatcher;
class DriveBar;
class QKeyEvent;
class QFrame;
class QLabel;
class ByteCountLabel;
class QLineEdit;
class QModelIndex;
class PanelFileModel;
class QProgressDialog;
class QStackedWidget;
class QStandardItemModel;
class QTreeView;

class FilePanel final : public QWidget
{
    Q_OBJECT

public:
    enum class SortColumn { Name, Ext, Size, Modified, Attributes };

    explicit FilePanel(const QString &name, QWidget *parent = nullptr);
    ~FilePanel() override;
    void setActive(bool active);
    void focusList();
    void showDriveMenu();
    bool openDirectory(const QString &path, const QString &cursorName = QStringLiteral(".."));
    void restoreDirectory(const QString &path);
    void connectServer(const QString &path);
    void focusRenamedItem(const QFileInfo &item, const QString &name);
    void focusCreatedFolder(const QString &directory, const QString &name);
    void stepHistory(int direction);
    void sortFiles(SortColumn column);
    void scanFolderSizes();
    void editItemName();
    QString directory() const;
    QString location() const;
    QString directoryAtCursor() const;
    void refreshNetworkDirectory();
    void refresh();
    void freezeListing();
    void resumeListing();
    void unmarkTransferred(const QSet<QString> &paths);
    void showResults(const QList<QFileInfo> &files, const DetailsByPath &details = {});
    bool resultView() const { return temporaryView() && !inArchive(); }
    void renameResults(const RenamedItems &renamed);
    void refreshResultAttributes(bool changed = false);
    void removeResults(const QSet<QString> &paths);
    void revealFile(const QFileInfo &file);
    std::shared_ptr<const ZipSource> archiveSource() const;
    void showArchiveNotice();
    bool networkContainer() const;
    bool fileSystemView() const { return !temporaryView() && !networkContainer(); }
    bool inArchive() const { return bool(archive_); }
    bool temporaryView() const { return temporaryModel_ != nullptr; }
    QFileInfo currentItem() const;
    QList<QFileInfo> selectedItems() const;
    bool singleFileSelected() const;
    QList<QFileInfo> operationItems() const;
    QList<QFileInfo> markedItems() const;

signals:
    void draggedFilesMoved(const QSet<QString> &paths);
    void filesDropped(const QList<QFileInfo> &items, const QString &folder, bool move);
    void trashRequested();
    void clipboardRequested(QKeySequence::StandardKey action);
    void selectionChanged();
    void currentItemChanged();
    void locationChanged();
    void directoryChanged(const QString &directory);
    void driveRequested(const QString &drive);
    void insertNameRequested();
    void commandTextEntered(const QString &text);
    void renameRequested(const QFileInfo &item, const QString &name);

private:
    bool eventFilter(QObject *object, QEvent *event) override;
    bool handleSelectionKey(const QKeyEvent *key);
    void queueFolderSize(const QFileInfo &folder);
    void startFolderSize();
    void scanRunningFolder(ScanLinks links);
    void selectByMask(int key);
    struct Totals {
        int files = 0;
        int folders = 0;
        qint64 bytes = 0;
        bool counting = false;
        bool incomplete = false;
    };
    void countRow(Totals &totals, const QModelIndex &index) const;
    void scheduleListingUpdate();
    void updateSelectionSummary();
    void editPath();
    void selectSearchMatch(int direction = 0);
    void closeSearch();
    void restoreCursor(const QString &name, int fallbackRow = 0);
    void restoreMarks(const QSet<QString> &names);
    void switchListing(QAbstractItemModel *source, const QModelIndex &root);
    void cancelDirectoryLoad();
    void finishDirectoryLoad();
    QFileSystemModel *makeLocalModel(const QString &directory);
    bool canUpdateListing() const;
    void updateWatchedDirectory();
    void loadLocalDirectory(const QString &directory, const QString &cursorName, qsizetype historyDestination,
                            quint64 request);
    void applySnapshotDirectory(const DirectorySnapshot &listing, const QString &cursorName, qsizetype historyDestination);
    bool openDirectory(const QString &path, const QString &cursorName, qsizetype historyDestination);
    void applyDirectory(const QString &directory, const QString &cursorName, qsizetype historyDestination,
                        QAbstractItemModel *source, const QModelIndex &root);
    void openItem(const QModelIndex &index);
    void goUp();
    bool openExistingParent();
    void showDirectoryPath();
    void showTemporary(QStandardItemModel *model, const QString &title, const QString &cursor);
    void leaveTemporary(bool navigating = false);
    void displayResults();
    void appendVisit(const QString &directory, const QList<QFileInfo> &files = {}, const DetailsByPath &details = {});
    void showArchiveFolder(const QString &cursor = QStringLiteral(".."));

    QLabel *pathLabel_;
    QLineEdit *pathEdit_;
    QStackedWidget *pathStack_;
    QFrame *pathRow_;
    QLineEdit *searchEdit_;
    DriveBar *driveBar_;
    QTreeView *view_;
    ByteCountLabel *selectionSummary_;
    Totals totals_;
    bool listingUpdatePending_ = false;
    QLabel *resultPath_;
    std::unique_ptr<ZipBrowser> archive_;
    QPointer<QFutureWatcher<QStringList>> attributeReader_;
    QStandardItemModel *temporaryModel_ = nullptr;
    QString savedCursor_;
    QSet<QString> savedMarks_;
    QString revealPath_;
    struct MissingFolder {
        QDeadlineTimer deadline{3000, Qt::PreciseTimer};
        QString cursor;
        int row = 0;
        QSet<QString> marks;
    };
    std::optional<MissingFolder> missingFolder_;
    QTimer *watchTimer_;
    QPointer<QFileSystemModel> pendingUpdate_;
    QFileSystemModel *localModel_ = nullptr;
    QStandardItemModel *networkModel_;
    QStandardItemModel *frozenModel_ = nullptr;
    PanelFileModel *filteredModel_;
    QPointer<QFutureWatcher<DirectorySnapshot>> directoryListing_;
    QPointer<QProgressDialog> directoryProgress_;
    QSet<QString> previousMarks_;
    QString previousCursor_;
    int previousCursorRow_ = 0;
    int renameCursorOffset_ = -1;
    QPointer<QWidget> focusBeforeProgress_;
    quint64 directoryRequest_ = 0;
    bool loadingDirectory_ = false;
    QString requestedDirectory_;
    QString connectingServer_;
    QFutureWatcher<DirectoryStats> *folderSizeWatcher_;
    QQueue<QString> pendingFolders_;
    QString runningFolder_;
    bool detectingLinks_ = false;
    bool runningFolderValid_ = false;
    QString directory_;
    struct Visit {
        QString directory;
        QList<QFileInfo> files;
        QString cursorPath;
        bool results = false;
        DetailsByPath details;
    };
    QList<Visit> history_;
    qsizetype historyIndex_ = -1;
};
