#pragma once

#include <QFileInfo>
#include <QList>
#include <QPointer>
#include <QQueue>
#include <QStringList>
#include <QWidget>

class QFileSystemModel;
struct DirectoryStats;
struct DirectorySnapshot;
template <typename T> class QFutureWatcher;
class QHBoxLayout;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QModelIndex;
class PanelFileModel;
class QStackedWidget;
class QStandardItemModel;
class QToolButton;
class QTreeView;

class FilePanel final : public QWidget
{
    Q_OBJECT

public:
    enum class SortColumn { Name, Size, Type, Modified };

    explicit FilePanel(const QString &name, QWidget *parent = nullptr);
    ~FilePanel() override;
    void setActive(bool active);
    void focusList();
    void showDriveMenu();
    bool openDirectory(const QString &path, const QString &cursorName = QStringLiteral(".."));
    void restoreDirectory(const QString &path);
    void stepHistory(int direction);
    void sortFiles(SortColumn column);
    void editItemName();
    QString directory() const;
    QString directoryAtCursor() const;
    void refreshNetworkDirectory();
    QFileInfo currentItem() const;
    QList<QFileInfo> selectedItems() const;
    QList<QFileInfo> markedItems() const;

signals:
    void selectionChanged();
    void currentItemChanged();
    void directoryChanged(const QString &directory);
    void driveRequested(const QString &drive);
    void commandTextEntered(const QString &text);
    void renameRequested(const QFileInfo &item, const QString &name);

private:
    bool eventFilter(QObject *object, QEvent *event) override;
    bool handleSelectionKey(const QKeyEvent *key);
    void queueFolderSize(const QFileInfo &folder);
    void startFolderSize();
    void updateSelectionSummary();
    void editPath();
    void refreshDriveButtons();
    void updateDriveButtons();
    void selectSearchMatch(int direction = 0);
    void closeSearch();
    void restoreCursor(bool folderLoaded);
    bool openDirectory(const QString &path, const QString &cursorName, qsizetype historyDestination);
    void applyDirectory(const QString &directory, const QString &cursorName, qsizetype historyDestination,
                        const QList<QFileInfo> *listing = nullptr);
    void openItem(const QModelIndex &index);
    void goUp();

    QLabel *pathLabel_;
    QLineEdit *pathEdit_;
    QStackedWidget *pathStack_;
    QLineEdit *searchEdit_;
    QHBoxLayout *driveBar_;
    QStringList drives_;
    QList<QToolButton *> driveButtons_;
    QTreeView *view_;
    QLabel *selectionSummary_;
    QFileSystemModel *model_;
    QStandardItemModel *networkModel_;
    PanelFileModel *filteredModel_;
    QPointer<QFutureWatcher<DirectorySnapshot>> networkListing_;
    QFutureWatcher<DirectoryStats> *folderSizeWatcher_;
    QQueue<QString> pendingFolders_;
    QString runningFolder_;
    bool runningFolderValid_ = false;
    QString directory_;
    QString pendingCursorName_;
    QStringList history_;
    qsizetype historyIndex_ = -1;
};
