#pragma once

#include "FileSearch.h"

#include <QHash>
#include <QKeySequence>
#include <QUrl>
#include <QMainWindow>
#include <memory>

enum class TransferMode;
struct ZipSource;
struct RenamedItems;

class FilePanel;
class OperationQueue;
class QAction;
class CommandLine;
class QFileInfo;
class QStackedWidget;
class QuickView;
class SpaceAnalyzer;

class CommanderWindow final : public QMainWindow
{
public:
    CommanderWindow();
    void focusActivePanel();

private:
    SearchSession search_;
    void closeEvent(QCloseEvent *event) override;
    FilePanel *oppositePanel(FilePanel *panel) const;
    void rememberDrivePath(const QString &directory);
    bool changeDrive(FilePanel *panel, const QString &drive);
    void openOppositeFolder(FilePanel *destination);
    void swapDirectories();
    void runCommand(const QString &command);
    void refreshNetworkPanels();
    void renameSearchHits(const RenamedItems &renamed);
    void removeSearchHits(const QSet<QString> &paths);
    void updateWindowTitle();
    void setActivePanel(FilePanel *panel);
    void updateQuickView();
    void toggleQuickView();
    void updateActions();
    void transferFiles(TransferMode mode, bool rename = false);
    void clipboardFiles(QKeySequence::StandardKey action);
    void beginTransfer(const QList<QFileInfo> &items, const QString &source,
                       const QString &destination, const QString &targetName, TransferMode mode, bool queued = false,
                       std::shared_ptr<const ZipSource> archive = {}, QList<QUrl> cutUrls = {});
    void renameItem(FilePanel *panel, const QFileInfo &item, const QString &name);
    void editSelectedFile();
    void createAndEditFile();
    void copySelectedPaths();
    void showShortcuts();
    void createFolder();
    void deleteItems(bool permanently);

    void confirmRemoval(const QList<QFileInfo> &items, bool permanently, SpaceAnalyzer *analyzer = nullptr);

    quint64 clipboardRevision_ = 0;
    FilePanel *leftPanel_;
    FilePanel *rightPanel_;
    FilePanel *activePanel_ = nullptr;
    OperationQueue *operations_;
    QStackedWidget *leftStack_;
    QStackedWidget *rightStack_;
    QuickView *quickView_;
    bool quickViewEnabled_ = false;
    QHash<QString, QString> lastDrivePaths_;
    CommandLine *commandLine_;
    QAction *attributesAction_ = nullptr;
    QAction *multiRenameAction_;
    QAction *compareAction_;
    QAction *analyzeAction_;
    QAction *scanSizesAction_;
    QAction *newFolderAction_;
    QAction *renameAction_;
    QAction *editAction_;
    QAction *copyAction_;
    QAction *moveAction_;
    QAction *trashAction_;
};
