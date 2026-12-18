#pragma once

#include <QHash>
#include <QMainWindow>
#include <memory>

class QTemporaryDir;
struct ZipSource;

class FilePanel;
class OperationQueue;
class QAction;
class CommandLine;
class QFileInfo;
class QStackedWidget;
class QuickView;

class CommanderWindow final : public QMainWindow
{
public:
    CommanderWindow();
    void focusActivePanel();

private:
    void closeEvent(QCloseEvent *event) override;
    FilePanel *oppositePanel(FilePanel *panel) const;
    void rememberDrivePath(const QString &directory);
    bool changeDrive(FilePanel *panel, const QString &drive);
    void openOppositeFolder(FilePanel *destination);
    void swapDirectories();
    void runCommand(const QString &command);
    void refreshNetworkPanels();
    void setActivePanel(FilePanel *panel);
    void updateQuickView();
    void toggleQuickView();
    void updateActions();
    void transferFiles(bool move);
    void clipboardFiles(bool paste);
    void beginTransfer(const QList<QFileInfo> &items, const QString &source,
                       const QString &destination, const QString &targetName, bool move, bool queued = false,
                       std::shared_ptr<QTemporaryDir> stage = {}, std::shared_ptr<const ZipSource> archive = {});
    void renameItem(FilePanel *panel, const QFileInfo &item, const QString &name);
    void editSelectedFile();
    void createAndEditFile();
    void copySelectedPaths();
    void showShortcuts();
    void createFolder();
    void deleteItems(bool permanently);

    FilePanel *leftPanel_;
    FilePanel *rightPanel_;
    FilePanel *activePanel_ = nullptr;
    OperationQueue *operations_;
    std::shared_ptr<QTemporaryDir> clipboardStage_;
    QStackedWidget *leftStack_;
    QStackedWidget *rightStack_;
    QuickView *quickView_;
    bool quickViewEnabled_ = false;
    QHash<QString, QString> lastDrivePaths_;
    CommandLine *commandLine_;
    QAction *multiRenameAction_;
    QAction *compareAction_;
    QAction *newFolderAction_;
    QAction *renameAction_;
    QAction *editAction_;
    QAction *copyAction_;
    QAction *moveAction_;
    QAction *trashAction_;
};
