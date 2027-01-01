#include "CommanderWindow.h"
#include "DriveBar.h"
#ifdef Q_OS_LINUX
#include "LinuxNetwork.h"
#include "ServerDialog.h"
#endif
#include "AppColors.h"

#include "CommandLine.h"
#include "FilePanel.h"
#include "FileAttributes.h"
#include "FileCompare.h"
#include "FileNames.h"
#include "MultiRename.h"
#include "FilePrograms.h"
#include "FileSearch.h"
#include "FileTransfer.h"
#include "NetworkTask.h"
#include "OperationQueue.h"
#include <QPushButton>
#include "QuickView.h"
#include "Terminal.h"
#include "SpaceAnalyzer.h"
#include <QPointer>
#include "UserSettings.h"
#include <QPlainTextEdit>
#include <QLabel>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QScreen>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QInputDialog>
#include <QKeySequence>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMimeData>
#include <QUrl>
#include <QMessageBox>
#include <QRegularExpression>
#include <QShortcut>
#include <QSplitter>
#include <QStackedWidget>
#include <QTimer>
#include <QToolBar>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QWindow>

namespace {

std::function<void()> unmarkOnQueue(FilePanel *panel, const QList<QFileInfo> &items)
{
    if (!panel)
        return {};
    return [panel, items] {
        QSet<QString> paths;
        for (const auto &item : items)
            paths.insert(item.absoluteFilePath());
        panel->unmarkTransferred(paths);
    };
}

QString queueSource(const QList<QFileInfo> &items)
{
    const auto first = QDir::toNativeSeparators(items.constFirst().filePath());
    return items.size() == 1 ? first : QStringLiteral("%1 (+%2 more)").arg(first).arg(items.size() - 1);
}

#ifdef Q_OS_WIN
const auto dropEffect = QStringLiteral("application/x-qt-windows-mime;value=\"Preferred DropEffect\"");
// Windows Shell DROPEFFECT_MOVE is a little-endian DWORD.
const QByteArray moveEffect = QByteArray::fromHex("02000000");
#elif defined(Q_OS_LINUX)
const auto gnomeFiles = QStringLiteral("x-special/gnome-copied-files");
const auto cutSelection = QStringLiteral("application/x-kde-cutselection");
#endif

bool clipboardCut(const QMimeData *data)
{
#ifdef Q_OS_WIN
    return data->data(dropEffect) == moveEffect;
#elif defined(Q_OS_LINUX)
    return data->data(cutSelection) == "1";
#else
    Q_UNUSED(data);
    return false;
#endif
}

void setClipboardFiles(const QList<QUrl> &urls, bool cut)
{
    auto *data = new QMimeData;
    data->setUrls(urls);
#ifdef Q_OS_WIN
    if (cut)
        data->setData(dropEffect, moveEffect);
#elif defined(Q_OS_LINUX)
    QByteArray copied(cut ? "cut" : "copy");
    for (const auto &url : urls)
        copied += '\n' + url.toEncoded();
    data->setData(gnomeFiles, copied);
    data->setData(cutSelection, cut ? "1" : "0");
#else
    Q_UNUSED(cut);
#endif
    QApplication::clipboard()->setMimeData(data);
}

QList<QUrl> clipboardUrls(const QMimeData *data)
{
    auto urls = data->urls();
#ifdef Q_OS_LINUX
    if (urls.isEmpty() && data->hasFormat(gnomeFiles)) {
        auto lines = data->data(gnomeFiles).split('\n');
        const auto action = lines.takeFirst().trimmed();
        if (action == "copy" || action == "cut") {
            for (const auto &line : lines)
                urls.append(QUrl::fromEncoded(line.trimmed(), QUrl::StrictMode));
        }
    }
#endif
    return urls;
}

bool entryExists(const QFileInfo &item)
{
    return item.exists() || item.isSymLink() || item.isJunction();
}

QString driveRoot(const QString &path)
{
#ifdef Q_OS_WIN
    const QString directory = QDir::fromNativeSeparators(path);
    if (directory.size() >= 3 && directory.at(1) == u':' && directory.at(2) == u'/')
        return directory.left(3).toUpper();
    return {};
#elif defined(Q_OS_LINUX)
    return DriveBar::mountForPath(path);
#else
    return QDir::isAbsolutePath(path) ? QStringLiteral("/") : QString();
#endif
}

void showReport(QWidget *parent, const QString &title, const QString &heading, const QStringList &items)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(title);
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(new QLabel(heading));
    auto *preview = new QPlainTextEdit;
    preview->setReadOnly(true);
    preview->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    preview->setFocusPolicy(Qt::StrongFocus);
    preview->setLineWrapMode(QPlainTextEdit::NoWrap);
    preview->setPlainText(items.join(u'\n'));
    layout->addWidget(preview);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    preview->setFocus();
    dialog.resize(760, 110 + qMin(14, int(items.size())) * preview->fontMetrics().lineSpacing());
    dialog.exec();
}

}

void reportFailures(QWidget *parent, const QString &title, const QString &verb, const QStringList &failures)
{
    if (failures.isEmpty())
        return;
    const QString heading = failures.size() == 1 ? QStringLiteral("1 item was not %1.").arg(verb)
        : QStringLiteral("%1 items were not %2.").arg(failures.size()).arg(verb);
    showReport(parent, title, heading, failures);
}

CommanderWindow::CommanderWindow()
    : leftPanel_(new FilePanel(QStringLiteral("Left pane"), this)),
      rightPanel_(new FilePanel(QStringLiteral("Right pane"), this)),
      leftStack_(new QStackedWidget(this)),
      rightStack_(new QStackedWidget(this)),
      quickView_(new QuickView(this)),
      commandLine_(new CommandLine(this))
{
    setStyleSheet(QStringLiteral(
        "QMenu::item { padding: 4px 16px 4px 9px; margin: 1px 4px; border-radius: 3px; }"
        "QMenu::item:selected:enabled, QMenuBar::item:selected:enabled {"
        " background-color: %1; color: white; }").arg(iconOrange.name()));
    const QSize saved = userSettings().value(QStringLiteral("window/size"), QSize(1100, 640)).toSize();
    resize(saved.boundedTo(screen()->availableGeometry().size()));

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    leftStack_->addWidget(leftPanel_);
    rightStack_->addWidget(rightPanel_);
    quickView_->hide();
    splitter->addWidget(leftStack_);
    splitter->addWidget(rightStack_);
    splitter->setChildrenCollapsible(false);
    splitter->setHandleWidth(3);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    auto *center = new QWidget(this);
    auto *layout = new QVBoxLayout(center);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(2);
    layout->addWidget(splitter, 1);
    operations_ = new OperationQueue(this);
    layout->addWidget(commandLine_);
    setCentralWidget(center);

    const auto insertName = [this] {
        const QString name = activePanel_->currentItem().fileName();
        if (!name.isEmpty())
            commandLine_->typeText(name.contains(u' ') ? u'"' + name + u'"' : name);
    };
    connect(commandLine_, &CommandLine::insertNameRequested, this, insertName);
    for (FilePanel *panel : {leftPanel_, rightPanel_}) {
        rememberDrivePath(panel->directory());
        connect(panel, &FilePanel::locationChanged, this, [this, panel] {
            if (panel == activePanel_)
                updateWindowTitle();
        });
        connect(panel, &FilePanel::directoryChanged, this, &CommanderWindow::rememberDrivePath);
        connect(panel, &FilePanel::driveRequested, this, [this, panel](const QString &drive) {
            changeDrive(panel, drive);
        });
        connect(panel, &FilePanel::filesDropped, this, [this](const QList<QFileInfo> &items, const QString &folder, bool move) {
            if (!items.isEmpty())
                beginTransfer(items, items.first().absolutePath(), folder, {}, move ? TransferMode::Move : TransferMode::Copy);
        });
        connect(panel, &FilePanel::draggedFilesMoved, this, &CommanderWindow::removeSearchHits);
        connect(panel, &FilePanel::clipboardRequested, this, &CommanderWindow::clipboardFiles);
        connect(panel, &FilePanel::renameRequested, this, [this, panel](const QFileInfo &item, const QString &name) {
            renameItem(panel, item, name);
        });
        connect(panel, &FilePanel::insertNameRequested, this, insertName);
        connect(panel, &FilePanel::commandTextEntered, this, [this, panel](const QString &text) {
            setActivePanel(panel);
            commandLine_->typeText(text);
        });
    }
    connect(commandLine_, &CommandLine::runRequested, this, &CommanderWindow::runCommand);
    connect(commandLine_, &CommandLine::returnToPanelRequested, this, &CommanderWindow::focusActivePanel);

    auto *commands = new QToolBar(QStringLiteral("File commands"), this);
    commands->setMovable(false);
    commands->setFloatable(false);
    commands->setToolButtonStyle(Qt::ToolButtonTextOnly);
    commands->setContextMenuPolicy(Qt::PreventContextMenu);
    commands->setStyleSheet(QStringLiteral(
        "QToolButton { background: palette(button); border: 1px solid palette(mid);"
        " border-radius: 4px; padding: 2px 6px; margin: 1px; }"
        "QToolButton:enabled:hover { background: palette(midlight); }"
        "QToolButton:enabled:pressed { background: palette(mid); }"));
    addToolBar(Qt::BottomToolBarArea, commands);

    auto addCommand = [this, commands](const QString &label, QKeyCombination key, auto handler) {
        QAction *action = commands->addAction(label);
        action->setShortcut(QKeySequence(key));
        connect(action, &QAction::triggered, this, handler);
        return action;
    };
    renameAction_ = new QAction(QStringLiteral("Rename"), this);
    renameAction_->setShortcut(QKeySequence(Qt::ShiftModifier | Qt::Key_F6));
    addAction(renameAction_);
    connect(renameAction_, &QAction::triggered, this, [this] {
        const auto marked = activePanel_->markedItems();
        if (marked.size() > 1)
            return;
        if (activePanel_->resultView() || marked.isEmpty() || marked.first().filePath() == activePanel_->currentItem().filePath())
            activePanel_->editItemName();
        else
            transferFiles(TransferMode::Move, true);
    });
    editAction_ = addCommand(QStringLiteral("F4 Edit"), Qt::Key_F4, [this] { editSelectedFile(); });
    copyAction_ = addCommand(QStringLiteral("F5 Copy"), Qt::Key_F5, [this] { transferFiles(TransferMode::Copy); });
    new QShortcut(QKeySequence(Qt::ShiftModifier | Qt::Key_F5), this, [this] { transferFiles(TransferMode::Duplicate); });
    moveAction_ = addCommand(QStringLiteral("F6 Move"), Qt::Key_F6, [this] { transferFiles(TransferMode::Move); });
    newFolderAction_ = addCommand(QStringLiteral("F7 New folder"), Qt::Key_F7, &CommanderWindow::createFolder);
    trashAction_ = addCommand(QStringLiteral("F8 Delete"), Qt::Key_F8, [this] { deleteItems(false); });
    for (auto *panel : {leftPanel_, rightPanel_})
        connect(panel, &FilePanel::trashRequested, trashAction_, &QAction::trigger);
    addCommand(QStringLiteral("F9 Terminal"), Qt::Key_F9, [this] {
        const QString directory = activePanel_->directory();
#ifdef Q_OS_LINUX
        if (activePanel_->networkContainer()) {
            QMessageBox::information(this, QStringLiteral("Open terminal"), QStringLiteral("Open a share to start a terminal in it."));
            return;
        }
#endif
        const QString program = FilePrograms::terminalProgram();
        const auto launch = [directory, program](const auto &canceled) {
            return !canceled() && openTerminal(directory, program);
        };
        const auto report = [this](bool opened) {
            if (!opened)
                QMessageBox::warning(this, QStringLiteral("Open terminal"), QStringLiteral("Could not start a terminal in the active folder."));
        };
        if (isNetworkPath(directory) || isNetworkPath(program))
            startTask<bool>(this, QStringLiteral("Opening terminal…"), launch, report);
        else
            report(launch([] { return false; }));
    });
    auto *file = menuBar()->addMenu(QStringLiteral("File"));
    auto *commandMenu = menuBar()->addMenu(QStringLiteral("Commands"));
    commandMenu->addAction(QStringLiteral("Operations queue"), this, [this] {
        operations_->showNormal();
        operations_->raise();
        operations_->activateWindow();
    });
    scanSizesAction_ = commandMenu->addAction(QStringLiteral("Scan folder sizes"), this, [this] {
        activePanel_->scanFolderSizes();
    });
    scanSizesAction_->setShortcut(QKeySequence(Qt::ControlModifier | Qt::Key_Period));
    analyzeAction_ = commandMenu->addAction(QStringLiteral("Inspect used space..."), this, [this] {
        auto *dialog = new SpaceAnalyzer(activePanel_->directory(), this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(dialog, &SpaceAnalyzer::revealRequested, this, [this, dialog](const QFileInfo &item) {
            // Allow the file list to come in front of the still-open analyzer.
            dialog->windowHandle()->setTransientParent(nullptr);
            raise();
            activateWindow();
            activePanel_->revealFile(item);
            focusActivePanel();
        });
        connect(dialog, &SpaceAnalyzer::removeRequested, this, [this, dialog](const auto &items, bool permanently) {
            confirmRemoval(items, permanently, dialog);
        });
        dialog->show();
    });
    analyzeAction_->setShortcut(QKeySequence(Qt::ControlModifier | Qt::Key_I));
    analyzeAction_->setStatusTip(tr("In the space map, Alt+click selects a file directly."));
    multiRenameAction_ = commandMenu->addAction(QStringLiteral("Multi-rename..."), this, [this] {
        if (operations_->busy()) {
            QMessageBox::information(this, QStringLiteral("Multi-rename"), QStringLiteral("Finish queued operations first."));
            return;
        }
        renameSearchHits(multiRename(activePanel_));
    });
    multiRenameAction_->setShortcut(QKeySequence(Qt::ControlModifier | Qt::Key_M));
    compareAction_ = commandMenu->addAction(QStringLiteral("Compare files..."), this, [this] {
        compareFiles(this, activePanel_->markedItems());
    });
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    attributesAction_ = file->addAction(QStringLiteral("Change attributes..."), this, [this] {
        auto *panel = activePanel_;
        const auto items = panel->selectedItems();
        changeFileAttributes(this, items, [this, items] {
            for (auto *pane : {leftPanel_, rightPanel_}) {
                if (pane->resultView())
                    pane->refreshResultAttributes();
                else if (pane->fileSystemView() && std::any_of(items.cbegin(), items.cend(), [pane](const auto &item) {
                    return pane->directory().compare(item.absolutePath(), Qt::CaseInsensitive) == 0;
                }))
                    pane->refresh();
            }
        });
    });
    attributesAction_->setShortcut(QKeySequence(Qt::ControlModifier | Qt::Key_T));
    file->addSeparator();
#endif
#ifdef Q_OS_LINUX
    file->addAction(QStringLiteral("Connect to server..."), this, [this] {
        const QString path = askServerConnection(this);
        if (!path.isEmpty())
            activePanel_->connectServer(path);
    });
    file->addSeparator();
#endif
    file->addAction(QStringLiteral("Exit"), this, &QWidget::close);
    auto *options = menuBar()->addMenu(QStringLiteral("Options"));
    options->addAction(QStringLiteral("Settings"), this, [this] { FilePrograms::configure(this); });
    auto *help = menuBar()->addMenu(QStringLiteral("Help"));
    auto *shortcuts = help->addAction(QStringLiteral("Shortcuts"), this, &CommanderWindow::showShortcuts);
    shortcuts->setShortcut(QKeySequence(Qt::Key_F1));
    help->addAction(QStringLiteral("About VovaCommander"), this, [this] {
        QMessageBox::about(this, QStringLiteral("About VovaCommander"),
                           QStringLiteral("VovaCommander %1\n\nA two-pane file manager.\nReleased under the MIT License.")
                               .arg(QApplication::applicationVersion()));
    });
    help->addAction(QStringLiteral("About Qt"), this, [this] { QMessageBox::aboutQt(this); });
    new QShortcut(QKeySequence(Qt::ControlModifier | Qt::Key_N), this, this, &CommanderWindow::copySelectedPaths);
    new QShortcut(QKeySequence(Qt::ShiftModifier | Qt::Key_F4), this, this, &CommanderWindow::createAndEditFile);
    new QShortcut(QKeySequence(Qt::ShiftModifier | Qt::Key_Delete), this, [this] { deleteItems(true); });
    new QShortcut(QKeySequence(Qt::ControlModifier | Qt::Key_Q), this, this, &CommanderWindow::toggleQuickView);
    const auto sortShortcut = [this](Qt::Key key, FilePanel::SortColumn column) {
        new QShortcut(QKeySequence(Qt::ControlModifier | key), this,
                      [this, column] { activePanel_->sortFiles(column); });
    };
    sortShortcut(Qt::Key_F3, FilePanel::SortColumn::Name);
    sortShortcut(Qt::Key_F4, FilePanel::SortColumn::Ext);
    sortShortcut(Qt::Key_F5, FilePanel::SortColumn::Modified);
    sortShortcut(Qt::Key_F6, FilePanel::SortColumn::Size);

    connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [this] { ++clipboardRevision_; });
    connect(leftPanel_, &FilePanel::selectionChanged, this, &CommanderWindow::updateActions);
    connect(rightPanel_, &FilePanel::selectionChanged, this, &CommanderWindow::updateActions);
    for (FilePanel *panel : {leftPanel_, rightPanel_}) {
        connect(panel, &FilePanel::currentItemChanged, this, [this, panel] {
            if (panel == activePanel_) {
                updateActions();
                updateQuickView();
            }
        });
    }

    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *now) {
        if (!now)
            return;
        if (leftPanel_->isAncestorOf(now))
            setActivePanel(leftPanel_);
        else if (rightPanel_->isAncestorOf(now))
            setActivePanel(rightPanel_);
    });

    auto switchPanel = [this] {
        setActivePanel(activePanel_ == leftPanel_ ? rightPanel_ : leftPanel_);
        focusActivePanel();
    };
    new QShortcut(QKeySequence(Qt::Key_Tab), this, switchPanel);
    new QShortcut(QKeySequence(Qt::SHIFT | Qt::Key_Backtab), this, switchPanel);
    auto selectDrive = [this](FilePanel *panel) {
        setActivePanel(panel);
        focusActivePanel();
        panel->showDriveMenu();
    };
    new QShortcut(QKeySequence(Qt::AltModifier | Qt::Key_F1), this,
                  [this, selectDrive] { selectDrive(leftPanel_); });
    new QShortcut(QKeySequence(Qt::AltModifier | Qt::Key_F2), this,
                  [this, selectDrive] { selectDrive(rightPanel_); });
    new QShortcut(QKeySequence(Qt::ControlModifier | Qt::Key_Left), this,
                  [this] { openOppositeFolder(leftPanel_); });
    new QShortcut(QKeySequence(Qt::ControlModifier | Qt::Key_Right), this,
                  [this] { openOppositeFolder(rightPanel_); });
    new QShortcut(QKeySequence(Qt::ControlModifier | Qt::Key_Backslash), this, [this] {
        const auto path = activePanel_->directory();
        auto root = path.startsWith(QStringLiteral("//")) ? path.section(u'/', 0, 3) : driveRoot(path);
#ifdef Q_OS_LINUX
        if (const auto share = LinuxNetwork::shareForPath(path); !share.path.isEmpty())
            root = share.path;
#endif
        if (!root.isEmpty())
            activePanel_->openDirectory(root);
    });
    new QShortcut(QKeySequence(Qt::ControlModifier | Qt::Key_R), this, [this] { activePanel_->refresh(); });
    new QShortcut(QKeySequence(Qt::AltModifier | Qt::Key_F7), this, [this] {
        if (!activePanel_->inArchive() && !activePanel_->networkContainer())
            findFiles(activePanel_, search_);
    });
    new QShortcut(QKeySequence(Qt::ControlModifier | Qt::Key_U), this, this, &CommanderWindow::swapDirectories);
    new QShortcut(QKeySequence(Qt::AltModifier | Qt::Key_Left), this, [this] { activePanel_->stepHistory(-1); });
    new QShortcut(QKeySequence(Qt::AltModifier | Qt::Key_Right), this, [this] { activePanel_->stepHistory(1); });
    setActivePanel(leftPanel_);

    const QSettings settings = userSettings();
    for (FilePanel *panel : {leftPanel_, rightPanel_}) {
        const QString key = panel == leftPanel_ ? QStringLiteral("panes/left") : QStringLiteral("panes/right");
        connect(panel, &FilePanel::directoryChanged, this, [this, panel, key](const QString &directory) {
            userSettings().setValue(key, directory);
            updateActions();
            if (panel == activePanel_)
                commandLine_->setDirectory(directory);
        });
        const QString previous = settings.value(key).toString();
        if (!previous.isEmpty())
            panel->restoreDirectory(previous);
    }
}

void CommanderWindow::closeEvent(QCloseEvent *event)
{
    if (operations_->busy()) {
        event->ignore();
        QMessageBox::information(this, QStringLiteral("Operations in progress"),
                                 QStringLiteral("Finish or cancel file operations before closing."));
        return;
    }
    const QSize normal = normalGeometry().size();
    if (normal.isValid())
        userSettings().setValue(QStringLiteral("window/size"), normal);
    QMainWindow::closeEvent(event);
}

FilePanel *CommanderWindow::oppositePanel(FilePanel *panel) const
{
    return panel == leftPanel_ ? rightPanel_ : leftPanel_;
}

void CommanderWindow::rememberDrivePath(const QString &directory)
{
    const QString root = driveRoot(directory);
    if (!root.isEmpty())
        lastDrivePaths_.insert(root, directory);
}

bool CommanderWindow::changeDrive(FilePanel *panel, const QString &drive)
{
    if (isNetworkContainer(drive)) {
        // A server button always lists the server's shares.
        panel->openDirectory(drive);
        setActivePanel(panel);
        focusActivePanel();
        return true;
    }
    const QString other = oppositePanel(panel)->directory();
    const QString root = driveRoot(drive);
    const QString remembered = driveRoot(other) == root ? other : lastDrivePaths_.value(root);
    const QFileInfo folder(remembered);
    const bool useRemembered = driveRoot(remembered) == root
        && (isNetworkPath(remembered) || (folder.isDir() && folder.isReadable()));
    if (!panel->openDirectory(useRemembered ? remembered : drive))
        return false;

    setActivePanel(panel);
    focusActivePanel();
    return true;
}

void CommanderWindow::openOppositeFolder(FilePanel *destination)
{
    const FilePanel *source = oppositePanel(destination);
    destination->openDirectory(source->directoryAtCursor());
}

void CommanderWindow::swapDirectories()
{
    const QString left = leftPanel_->directory();
    const QString right = rightPanel_->directory();
    if (left != right && leftPanel_->openDirectory(right) && !rightPanel_->openDirectory(left))
        leftPanel_->openDirectory(left);
    focusActivePanel();
}

void CommanderWindow::runCommand(const QString &command)
{
#ifdef Q_OS_WIN
    const QString trimmed = command.trimmed();
    static const QRegularExpression driveLetter(QStringLiteral("^[A-Za-z]:$"));
    if (driveLetter.match(trimmed).hasMatch()) {
        if (changeDrive(activePanel_, trimmed.toUpper() + u'/')) {
            commandLine_->acceptCommand(command);
            focusActivePanel();
        }
        return;
    }
#endif
    const QString path = commandLine_->directoryCommandPath(command);
    if (!path.isEmpty()) {
        if (activePanel_->openDirectory(path)) {
            commandLine_->acceptCommand(command);
            focusActivePanel();
        }
        return;
    }
    const QString directory = activePanel_->directory();
#ifdef Q_OS_LINUX
    if (activePanel_->networkContainer()) {
        QMessageBox::information(this, QStringLiteral("Run command"), QStringLiteral("Open a share to run commands in it."));
        return;
    }
#endif
    const auto launch = [command, directory](const auto &canceled) {
        if (canceled())
            return false;
        if (command.trimmed() == QStringLiteral("."))
            return FilePrograms::openAssociatedFile(directory);
        return startShellCommand(command, directory);
    };
    const auto report = [this, command](bool started) {
        if (started)
            commandLine_->acceptCommand(command);
        else
            QMessageBox::warning(this, QStringLiteral("Run command"), QStringLiteral("Could not start a command in the active folder."));
    };
    if (isNetworkPath(directory))
        startTask<bool>(this, QStringLiteral("Starting command…"), launch, report);
    else
        report(launch([] { return false; }));
}

void CommanderWindow::focusActivePanel()
{
    activePanel_->focusList();
}

void CommanderWindow::updateWindowTitle()
{
    QString location = activePanel_->location();
#ifdef Q_OS_LINUX
    location = LinuxNetwork::displayPath(location);
#endif
    const auto folder = QDir::toNativeSeparators(shortFolderPath(location));
    setWindowTitle(QStringLiteral("%1 - VC %2").arg(folder, QApplication::applicationVersion()));
}

void CommanderWindow::setActivePanel(FilePanel *panel)
{
    if (activePanel_ == panel)
        return;
    activePanel_ = panel;
    updateWindowTitle();
    commandLine_->setDirectory(panel->directory());
    leftPanel_->setActive(panel == leftPanel_);
    rightPanel_->setActive(panel == rightPanel_);
    updateActions();
    updateQuickView();
}

void CommanderWindow::updateQuickView()
{
    if (!quickViewEnabled_)
        return;

    const bool leftIsActive = activePanel_ == leftPanel_;
    auto *source = leftIsActive ? leftStack_ : rightStack_;
    auto *destination = leftIsActive ? rightStack_ : leftStack_;
    source->setCurrentWidget(activePanel_);
    if (destination->indexOf(quickView_) < 0) {
        source->removeWidget(quickView_);
        destination->addWidget(quickView_);
    }
    destination->setCurrentWidget(quickView_);
    quickView_->showItem(activePanel_->inArchive() ? QFileInfo() : activePanel_->currentItem());
}

void CommanderWindow::toggleQuickView()
{
    quickViewEnabled_ = !quickViewEnabled_;
    if (quickViewEnabled_) {
        updateQuickView();
    } else {
        leftStack_->setCurrentWidget(leftPanel_);
        rightStack_->setCurrentWidget(rightPanel_);
        quickView_->cancel();
        focusActivePanel();
    }
}

void CommanderWindow::updateActions()
{
    const QList<QFileInfo> items = activePanel_->selectedItems();
    const qsizetype count = items.size();
    const bool singleFile = !activePanel_->inArchive() && count == 1 && items.constFirst().isFile();
    const bool writable = activePanel_->fileSystemView();
    const bool fileItems = writable || activePanel_->resultView();
    if (attributesAction_)
        attributesAction_->setEnabled(fileItems && count > 0);
    analyzeAction_->setEnabled(writable && !activePanel_->directory().isEmpty());
    scanSizesAction_->setEnabled(fileItems && !activePanel_->directory().isEmpty());
    multiRenameAction_->setEnabled(fileItems && count > 0);
    compareAction_->setEnabled(!activePanel_->inArchive() && canCompareFiles(items));
    newFolderAction_->setEnabled(writable);
    renameAction_->setEnabled(fileItems && count == 1);
    editAction_->setEnabled(singleFile || activePanel_->inArchive());
    copyAction_->setEnabled(count > 0);
    moveAction_->setEnabled(fileItems && count > 0);
    trashAction_->setEnabled(fileItems && count > 0 && QFile::supportsMoveToTrash());

}

void CommanderWindow::editSelectedFile()
{
    if (activePanel_->inArchive())
        return activePanel_->showArchiveNotice();
    const QList<QFileInfo> items = activePanel_->selectedItems();
    if (items.size() != 1 || !items.constFirst().isFile())
        return;

    const QFileInfo item = items.constFirst();
    const bool network = isNetworkPath(item.absoluteFilePath()) || isNetworkPath(FilePrograms::configuredEditor());
    runFileTask(this, network, QStringLiteral("Opening file…"), [item](const auto &canceled) {
        return QFileInfo(item.absoluteFilePath()).isFile() && !canceled() && FilePrograms::openEditor(item);
    }, [this, item](bool opened) {
        if (!opened)
            QMessageBox::warning(this, QStringLiteral("Edit file"),
                                 QStringLiteral("Could not open “%1”. Check the program in Options.").arg(item.fileName()));
    });
}

void CommanderWindow::createAndEditFile()
{
    if (activePanel_->inArchive())
        return activePanel_->showArchiveNotice();
    if (!activePanel_->fileSystemView())
        return;
    const QDir directory(activePanel_->directory());
    bool accepted = false;
    const QString title = QStringLiteral("Create or edit file");
    const QString name = QInputDialog::getText(this, title, QStringLiteral("File name"),
                                               QLineEdit::Normal, activePanel_->currentItem().fileName(), &accepted);
    if (!accepted)
        return;
    if (!validName(name)) {
        QMessageBox::warning(this, title, QStringLiteral("Enter a valid file name."));
        return;
    }

    const QString path = directory.filePath(name);
    const bool network = isNetworkPath(path) || isNetworkPath(FilePrograms::configuredEditor());
    runFileTask(this, network, QStringLiteral("Creating or editing file…"), [path](const auto &canceled) {
        QFileInfo item(path);
        if (!entryExists(item) && !canceled()) {
            QFile file(path);
            if (file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
                file.close();
            item.refresh();
        }
        return item.isFile() && !canceled() && FilePrograms::openEditor(item);
    }, [this, name, title](bool opened) {
        if (!opened)
            QMessageBox::warning(this, title, QStringLiteral("Could not create or edit “%1”.").arg(name));
    }, [this] { refreshNetworkPanels(); });
}

void CommanderWindow::copySelectedPaths()
{
    QStringList paths;
    for (const QFileInfo &item : activePanel_->selectedItems())
        paths.append(QDir::toNativeSeparators(item.absoluteFilePath()));
    if (!paths.isEmpty())
        QApplication::clipboard()->setText(paths.join(u'\n'));
}

void CommanderWindow::showShortcuts()
{
    QDialog dialog(this);
    dialog.setWindowTitle(QStringLiteral("Keyboard shortcuts"));
    dialog.resize(660, 620);
    auto *list = new QTreeWidget(&dialog);
    list->setHeaderLabels({QStringLiteral("Shortcut"), QStringLiteral("Action")});
    list->setRootIsDecorated(false);
    const auto add = [list](const QString &keys, const QString &description) {
        new QTreeWidgetItem(list, {keys, description});
    };
    add(QStringLiteral("Tab / Shift+Tab"), QStringLiteral("Switch file panes"));
    add(QStringLiteral("Enter / Backspace"), QStringLiteral("Open the current item / Go to the parent folder"));
    add(QStringLiteral("Alt+F1 / Alt+F2"), QStringLiteral("Open the left / right drive menu, then press a drive letter"));
    add(QStringLiteral("Alt+Left / Alt+Right"), QStringLiteral("Go back / forward in the active pane"));
    add(QStringLiteral("Ctrl+Left / Ctrl+Right"), QStringLiteral("Open a folder on the left / right and keep the current pane active"));
    add(QStringLiteral("Ctrl+\\"), QStringLiteral("Open the drive or share root"));
    add(QStringLiteral("Ctrl+I"), QStringLiteral("Inspect used space in the active folder or drive"));
    add(QStringLiteral("Ctrl+."), QStringLiteral("Scan folder sizes from the cursor, wrapping to the top"));
    add(QStringLiteral("Alt+click"), QStringLiteral("Select a file directly in the space map"));
    add(QStringLiteral("Ctrl+T"), QStringLiteral("Change attributes of selected items"));
    add(QStringLiteral("Ctrl+M"), QStringLiteral("Multi-rename selected items"));
    add(QStringLiteral("Ctrl+R"), QStringLiteral("Refresh the active pane"));
    add(QStringLiteral("Ctrl+A"), QStringLiteral("Select all files and folders"));
    add(QStringLiteral("Num + / Num -"), QStringLiteral("Select / deselect files and folders by wildcard"));
    add(QStringLiteral("Num *"), QStringLiteral("Invert file selection"));
    add(QStringLiteral("Alt+F7"), QStringLiteral("Find files or folders by name, text, size or date"));
    add(QStringLiteral("Ctrl+C / Ctrl+X / Ctrl+V"), QStringLiteral("Copy / Cut / Paste into the active folder"));
    add(QStringLiteral("Ctrl+U"), QStringLiteral("Swap pane folders"));
    add(QStringLiteral("Alt+character"), QStringLiteral("Find by prefix. Up and Down cycle through matches."));
    add(QStringLiteral("Ctrl+Enter"), QStringLiteral("Insert the current name into the command line"));
    add(QStringLiteral("Ctrl+Down"), QStringLiteral("Show recent commands matching the typed prefix"));
    add(QStringLiteral("F2"), QStringLiteral("Queue a copy, move or deletion in its dialog"));
    add(QStringLiteral("F1"), QStringLiteral("Show keyboard shortcuts"));
    add(QStringLiteral("F4"), QStringLiteral("Edit the selected file"));
    add(QStringLiteral("Ctrl+F3 / Ctrl+F4"), QStringLiteral("Sort files by name / extension"));
    add(QStringLiteral("Ctrl+F5 / Ctrl+F6"), QStringLiteral("Sort files by modification time / size"));
    add(QStringLiteral("Shift+F4"), QStringLiteral("Create or edit a named file"));
    add(QStringLiteral("F5"), QStringLiteral("Copy files and folders, including from a ZIP archive"));
    add(QStringLiteral("Shift+F5"), QStringLiteral("Duplicate one file or folder in the same directory"));
    add(QStringLiteral("F6"), QStringLiteral("Move files and folders to the opposite pane"));
    add(QStringLiteral("Shift+F6"), QStringLiteral("Rename in place (always inline in search results)"));
    add(QStringLiteral("F7"), QStringLiteral("Create a folder"));
    add(QStringLiteral("F8 / Delete"), QStringLiteral("Move selected items to the trash from the file list"));
    add(QStringLiteral("Shift+Delete"), QStringLiteral("Permanently delete selected items"));
    add(QStringLiteral("F9"), QStringLiteral("Open a terminal"));
    add(QStringLiteral("Ctrl+N"), QStringLiteral("Copy full paths to the clipboard"));
    add(QStringLiteral("Ctrl+Q"), QStringLiteral("Toggle Quick View in the opposite pane"));
    add(QStringLiteral("Insert / Space"), QStringLiteral("Toggle selection (Space on a folder also counts its size)"));
    add(QStringLiteral("Shift+Up / Shift+Down"), QStringLiteral("Toggle the current row, then move up / down"));
    add(QStringLiteral("Page Up / Page Down"), QStringLiteral("Move the cursor without changing selection"));
    add(QStringLiteral("Shift+Click / Ctrl+Click"), QStringLiteral("Select a range / Add an item"));
    add(QStringLiteral("Escape"), QStringLiteral("Return from the command line, path editor, or name search"));
    list->resizeColumnToContents(0);
    list->setColumnWidth(0, list->columnWidth(0) + 10);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto *layout = new QVBoxLayout(&dialog);
    layout->addWidget(list);
    layout->addWidget(buttons);
    dialog.exec();
}

void CommanderWindow::transferFiles(TransferMode mode, bool rename)
{
    FilePanel *panel = activePanel_;
    const bool move = mode == TransferMode::Move;
    const bool localName = rename || mode == TransferMode::Duplicate;
    const auto items = localName ? panel->selectedItems() : panel->operationItems();
    if (items.isEmpty() || (localName && items.size() != 1))
        return;
    if (localName) {
        if (panel->inArchive())
            return panel->showArchiveNotice();
        const auto &item = items.constFirst();
        if (!item.isFile() && !item.isDir())
            return;
    }

    const FilePanel *otherPanel = oppositePanel(activePanel_);
    if ((!localName && !otherPanel->fileSystemView()) || (move && !panel->fileSystemView() && !panel->resultView())) {
        QMessageBox::warning(this, QStringLiteral("Transfer"), QStringLiteral("Choose a regular destination folder first."));
        return;
    }
    const QString source = localName ? items.constFirst().absolutePath() : panel->directory();
    QDir destination(localName ? source : otherPanel->directory());
    const QString title = move ? QStringLiteral("Move items") : QStringLiteral("Copy items");
    if (move && !rename && (otherPanel->directory().isEmpty() || (!panel->resultView() && destination.absolutePath() == source))) {
        QMessageBox::warning(this, title, QStringLiteral("Open a different destination folder in the opposite pane."));
        return;
    }

    QString targetName;
    bool queued = false;
    if (move && !rename) {
        const QString prompt = QStringLiteral("Move %1 selected item(s) to\n%2?")
            .arg(items.size()).arg(QDir::toNativeSeparators(destination.path()));
        QMessageBox confirmation(QMessageBox::Question, title, prompt, QMessageBox::Yes | QMessageBox::Cancel, this);
        confirmation.setDefaultButton(QMessageBox::Yes);
        auto *queue = confirmation.addButton(QStringLiteral("F2 Queue"), QMessageBox::ActionRole);
        queue->setShortcut(Qt::Key_F2);
        const int result = confirmation.exec();
        queued = confirmation.clickedButton() == queue;
        if (!queued && result != QMessageBox::Yes)
            return;
    } else {
        QString defaultPath;
        if (!localName) {
            if (otherPanel->directory().isEmpty())
                destination = QDir(source);
            defaultPath = destination.absolutePath();
            if (!defaultPath.endsWith(u'/'))
                defaultPath += u'/';
        }
        if (items.size() == 1)
            defaultPath += items.constFirst().fileName();
        QInputDialog prompt(this);
        prompt.setWindowTitle(title);
        prompt.setLabelText(QStringLiteral("Destination path"));
        const QString nativePath = QDir::toNativeSeparators(defaultPath);
        prompt.setTextValue(nativePath);
        if (auto *edit = prompt.findChild<QLineEdit *>()) {
            if (localName) {
                // QInputDialog selects the whole field as it opens.
                const auto length = renameSelectionLength(items.constFirst(), nativePath);
                QTimer::singleShot(0, edit, [edit, length] { edit->setSelection(0, int(length)); });
            } else {
                edit->selectAll();
            }
        }
        prompt.resize(qBound(540, fontMetrics().horizontalAdvance(nativePath) + 60, 820), prompt.sizeHint().height());
        auto *queue = prompt.findChild<QDialogButtonBox *>()->addButton(QStringLiteral("F2 Queue"), QDialogButtonBox::ActionRole);
        queue->setShortcut(Qt::Key_F2);
        connect(queue, &QPushButton::clicked, &prompt, [&] { queued = true; prompt.accept(); });
        if (prompt.exec() != QDialog::Accepted)
            return;
        const QString entered = QDir::fromNativeSeparators(prompt.textValue());
        if (entered.isEmpty()) {
            QMessageBox::warning(this, title, QStringLiteral("Enter a destination path."));
            return;
        }
        const QString target = QDir(source).absoluteFilePath(entered);
        if (items.size() == 1 && !entered.endsWith(u'/')) {
            const QFileInfo entry(target);
            targetName = entry.fileName();
            if (!validName(targetName)) {
                QMessageBox::warning(this, title, QStringLiteral("Enter a valid destination name."));
                return;
            }
            destination = entry.absoluteDir();
            if (rename && destination == QDir(source)
                && targetName.compare(items.first().fileName(), Qt::CaseInsensitive) == 0) {
                renameItem(panel, items.first(), targetName);
                return;
            }
        } else {
            destination = QDir(target);
        }
    }

    beginTransfer(items, source, destination.absolutePath(), targetName, mode, queued, panel->archiveSource());
}

void CommanderWindow::clipboardFiles(QKeySequence::StandardKey action)
{
    if (activePanel_->inArchive())
        return activePanel_->showArchiveNotice();
    if (action != QKeySequence::Paste) {
        const bool cut = action == QKeySequence::Cut;
        if (cut && !activePanel_->fileSystemView() && !activePanel_->resultView())
            return;
        QList<QUrl> urls;
        for (const auto &item : activePanel_->operationItems())
            urls.append(QUrl::fromLocalFile(item.absoluteFilePath()));
        if (!urls.isEmpty())
            setClipboardFiles(urls, cut);
        return;
    }
    const QString destination = activePanel_->directory();
    if (!activePanel_->fileSystemView() || destination.isEmpty())
        return;
    const auto *data = QApplication::clipboard()->mimeData();
    if (!data)
        return;
    const bool cut = clipboardCut(data);
    const auto urls = clipboardUrls(data);
    QList<QFileInfo> items;
    for (const auto &url : urls) {
        if (!url.isValid() || !url.isLocalFile() || !QDir::isAbsolutePath(url.toLocalFile()))
            continue;
        const QFileInfo item(url.toLocalFile());
        if (item.fileName().isEmpty() || (cut && item.absolutePath() == destination))
            continue;
        items.append(item);
    }
    if (!items.isEmpty())
        beginTransfer(items, items.first().absolutePath(), destination, {},
                      cut ? TransferMode::Move : TransferMode::Paste, false, {}, cut ? urls : QList<QUrl>{});
}

void CommanderWindow::beginTransfer(const QList<QFileInfo> &items, const QString &source,
                                    const QString &destination, const QString &targetName, TransferMode mode, bool queued,
                                    std::shared_ptr<const ZipSource> archive, QList<QUrl> cutUrls)
{
    const auto revision = clipboardRevision_;
    const bool move = mode == TransferMode::Move;
    const QString title = move ? QStringLiteral("Move items") : QStringLiteral("Copy items");
    FilePanel *sourcePanel = activePanel_;
    if (!archive && !sourcePanel->temporaryView() && sourcePanel->directory() != source)
        sourcePanel = oppositePanel(sourcePanel);
    const auto operation = archive ? QStringLiteral("Extract") : move ? QStringLiteral("Move") : QStringLiteral("Copy");
    const auto target = targetName.isEmpty() ? destination : QDir(destination).filePath(targetName);
    operations_->submit(queued, operation, queueSource(items), QDir::toNativeSeparators(target), [=](auto state, auto done) {
        if (!state->background && !archive) {
            leftPanel_->freezeListing();
            rightPanel_->freezeListing();
            state->releasePanels = [this] {
                leftPanel_->resumeListing();
                rightPanel_->resumeListing();
            };
        }
        state->itemsCompleted = [this, sourcePanel, move, pending = cutUrls, version = revision]
                                (const QSet<QString> &paths, bool background) mutable {
            if (!background)
                sourcePanel->unmarkTransferred(paths);
            if (move)
                removeSearchHits(paths);
            // Leave skipped items available to retry. Never replace a newer clipboard.
            if (pending.isEmpty() || version != clipboardRevision_)
                return;
            pending.removeIf([&](const QUrl &url) { return paths.contains(url.toLocalFile()); });
            if (pending.isEmpty())
                QApplication::clipboard()->clear();
            else
                setClipboardFiles(pending, true);
            version = clipboardRevision_;
        };
        startFileTransfer(this, items, source, destination, targetName, mode,
                          [this, title, move](const FileTransferResult &result) {
            if (!result.validDestination) {
                QMessageBox::warning(this, title, move
                    ? QStringLiteral("Open a different destination folder in the opposite pane.")
                    : QStringLiteral("Choose an existing destination folder and a different name for a local copy."));
                return;
            }
            reportFailures(this, result.skippedFiles.isEmpty() ? title : QStringLiteral("Skipped files"),
                           move ? QStringLiteral("moved") : QStringLiteral("copied"),
                           result.skippedFiles + result.failures);
        }, [this, done] {
            updateActions();
            refreshNetworkPanels();
            done();
        }, state, archive);
    }, unmarkOnQueue(sourcePanel, items));
}

void CommanderWindow::renameItem(FilePanel *panel, const QFileInfo &item, const QString &name)
{
    if (name == item.fileName())
        return;

    if (!validName(name)) {
        QMessageBox::warning(this, QStringLiteral("Rename"), QStringLiteral("Enter a valid file or folder name."));
        return;
    }

    RenamedItems renamed;
    renamed.add(item, name);
    runFileTask(this, isNetworkPath(item.absoluteFilePath()), QStringLiteral("Renaming item…"),
                [item, name](const auto &canceled) -> QString {
        QDir folder = item.absoluteDir();
        const QFileInfo target(folder.filePath(name));
        const bool caseOnly = name.compare(item.fileName(), Qt::CaseInsensitive) == 0
            && !item.canonicalFilePath().isEmpty()
            && target.canonicalFilePath() == item.canonicalFilePath();
        if (entryExists(target) && !caseOnly)
            return QStringLiteral("The folder already contains the name “%1”.").arg(name);
        if (!canceled() && !folder.rename(item.fileName(), name))
            return QStringLiteral("Could not rename “%1”.").arg(item.fileName());
        return {};
    }, [this, panel, item, name, renamed](const QString &error) {
        if (!error.isEmpty())
            QMessageBox::warning(this, QStringLiteral("Rename"), error);
        else {
            renameSearchHits(renamed);
            panel->focusRenamedItem(item, name);
        }
    }, [this, panel] { oppositePanel(panel)->refreshNetworkDirectory(); });
}

void CommanderWindow::createFolder()
{
    FilePanel *const panel = activePanel_;
    if (!panel->fileSystemView() || panel->directory().isEmpty())
        return;
    const QDir directory(panel->directory());
    bool accepted = false;
    const QString name = QInputDialog::getText(this, QStringLiteral("New folder"), QStringLiteral("Folder name"),
                                               QLineEdit::Normal, panel->currentItem().fileName(), &accepted);
    if (!accepted)
        return;

    if (!validName(name)) {
        QMessageBox::warning(this, QStringLiteral("New folder"), QStringLiteral("Enter a valid folder name."));
        return;
    }
    runFileTask(this, isNetworkPath(directory.absolutePath()), QStringLiteral("Creating folder…"),
                [directory, name](const auto &canceled) { return !canceled() && directory.mkdir(name); },
                [this, panel, directory, name](bool created) {
        if (created) {
            panel->focusCreatedFolder(directory.absolutePath(), name);
            oppositePanel(panel)->refreshNetworkDirectory();
        } else {
            QMessageBox::warning(this, QStringLiteral("New folder"), QStringLiteral("Could not create folder “%1”.").arg(name));
        }
    });
}

void CommanderWindow::deleteItems(bool permanently)
{
    if (!activePanel_->fileSystemView() && !activePanel_->resultView())
        return;
    confirmRemoval(activePanel_->operationItems(), permanently);
}

void CommanderWindow::confirmRemoval(const QList<QFileInfo> &items, bool permanently, SpaceAnalyzer *analyzer)
{
    if (items.isEmpty())
        return;
    QWidget *owner = analyzer ? static_cast<QWidget *>(analyzer) : this;
    const QString title = permanently ? QStringLiteral("Permanently delete") : QStringLiteral("Move to trash");
    const QString prompt = permanently
        ? QStringLiteral("Permanently delete %1 selected item(s)? This bypasses the Recycle Bin.")
        : QStringLiteral("Move %1 selected item(s) to the trash?");
    QMessageBox confirmation(
        QMessageBox::Question, title,
        prompt.arg(items.size()),
        QMessageBox::Yes | QMessageBox::Cancel, owner);
    confirmation.setTextFormat(Qt::PlainText);
    confirmation.setDefaultButton(QMessageBox::Yes);
    confirmation.setEscapeButton(QMessageBox::Cancel);
    QStringList names;
    for (const QFileInfo &item : items)
        names.append(activePanel_->resultView() ? QDir::toNativeSeparators(item.absoluteFilePath()) : item.fileName());
    confirmation.setInformativeText(names.constFirst());
    if (names.size() > 1)
        confirmation.setDetailedText(names.join(u'\n'));
    auto *queue = confirmation.addButton(QStringLiteral("F2 Queue"), QMessageBox::ActionRole);
    queue->setShortcut(Qt::Key_F2);
    const int result = confirmation.exec();
    const bool queued = confirmation.clickedButton() == queue;
    if (!queued && result != QMessageBox::Yes)
        return;

    const QFileInfo &item = items.constFirst();
    if (items.size() == 1 && !item.isSymLink() && !item.isJunction() && item.isDir()
        && !QDir(item.absoluteFilePath()).isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot)) {
        QMessageBox warning(QMessageBox::Warning, title,
                            permanently ? QStringLiteral("Permanently delete this folder and all its contents?")
                                        : QStringLiteral("Move this folder and all its contents to the trash?"),
                            QMessageBox::Yes | QMessageBox::Cancel, owner);
        warning.setTextFormat(Qt::PlainText);
        warning.setInformativeText(QStringLiteral("The folder “%1” is not empty.").arg(item.fileName()));
        warning.setDefaultButton(QMessageBox::Yes);
        warning.setEscapeButton(QMessageBox::Cancel);
        if (warning.exec() != QMessageBox::Yes)
            return;
    }

    QPointer<SpaceAnalyzer> view(analyzer);
    operations_->submit(queued, title, queueSource(items), {}, [=](auto state, auto done) {
        state->itemsCompleted = [this, view](const QSet<QString> &paths, bool) {
            if (view)
                view->markRemoved(paths);
            removeSearchHits(paths);
        };
        startFileRemoval(this, items, permanently, [this, title](const QStringList &failures) {
            reportFailures(this, title, QStringLiteral("deleted"), failures);
        }, [this, done, view, state] {
            updateActions();
            refreshNetworkPanels();
            if (view && !state->background)
                view->activateWindow();
            done();
        }, state);
    }, unmarkOnQueue(analyzer ? nullptr : activePanel_, items));
}

void CommanderWindow::renameSearchHits(const RenamedItems &renamed)
{
    if (renamed.names.isEmpty())
        return;
    for (auto &item : search_.matches)
        renamed.update(item);
    leftPanel_->renameResults(renamed);
    rightPanel_->renameResults(renamed);
}

void CommanderWindow::removeSearchHits(const QSet<QString> &paths)
{
    search_.matches.removeIf([&](const QFileInfo &file) {
        const auto path = file.absoluteFilePath();
        return paths.contains(path) || hasSelectedAncestor(path, paths);
    });
    leftPanel_->removeResults(paths);
    rightPanel_->removeResults(paths);
}

void CommanderWindow::refreshNetworkPanels()
{
    leftPanel_->refreshNetworkDirectory();
    rightPanel_->refreshNetworkDirectory();
}
