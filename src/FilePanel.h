#pragma once

#include <QFileInfo>
#include <QList>
#include <QQueue>
#include <QStringList>
#include <QWidget>

class QFileSystemModel;
struct DirectoryStats;
template <typename T> class QFutureWatcher;
class QHBoxLayout;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QModelIndex;
class PanelFileModel;
class QStackedWidget;
class QToolButton;
class QTreeView;

class FilePanel final : public QWidget
{
    Q_OBJECT

public:
    explicit FilePanel(const QString &name, QWidget *parent = nullptr);
    ~FilePanel() override;
    void setActive(bool active);
    void focusList();
    void showDriveMenu();
    bool openDirectory(const QString &path, const QString &cursorName = QStringLiteral(".."));
    QString directory() const;
    QFileInfo currentItem() const;
    QList<QFileInfo> selectedItems() const;
    QList<QFileInfo> markedItems() const;

signals:
    void selectionChanged();
    void currentItemChanged();
    void directoryChanged(const QString &directory);
    void driveRequested(const QString &drive);
    void commandTextEntered(const QString &text);

private:
    bool eventFilter(QObject *object, QEvent *event) override;
    bool handleSelectionKey(const QKeyEvent *key);
    void queueFolderSize(const QFileInfo &folder);
    void startFolderSize();
    void editPath();
    void refreshDriveButtons();
    void updateDriveButtons();
    void updateFilterSelection();
    void closeFilter();
    void restoreCursor(bool folderLoaded);
    void openItem(const QModelIndex &index);
    void goUp();

    QLabel *pathLabel_;
    QLineEdit *pathEdit_;
    QStackedWidget *pathStack_;
    QLineEdit *filterEdit_;
    QToolButton *upButton_;
    QHBoxLayout *driveBar_;
    QStringList drives_;
    QList<QToolButton *> driveButtons_;
    QTreeView *view_;
    QFileSystemModel *model_;
    PanelFileModel *filteredModel_;
    QFutureWatcher<DirectoryStats> *folderSizeWatcher_;
    QQueue<QString> pendingFolders_;
    QString runningFolder_;
    bool runningFolderValid_ = false;
    QString directory_;
    QString pendingCursorName_;
};
