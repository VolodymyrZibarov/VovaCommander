#include "CommanderWindow.h"

#include "CommandLine.h"
#include "FilePanel.h"
#include "FilePrograms.h"
#include "NetworkTask.h"
#include "QuickView.h"
#include "Terminal.h"
#include "UserSettings.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirListing>
#include <QFile>
#include <QInputDialog>
#include <QKeySequence>
#include <QLineEdit>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QRegularExpression>
#include <QShortcut>
#include <QSplitter>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QToolBar>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <filesystem>

namespace {

bool validName(const QString &name)
{
    if (name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral("..")
        || name.contains(u'/') || name.contains(u'\0')) {
        return false;
    }
#ifdef Q_OS_WIN
    static const QRegularExpression invalidCharacters(QStringLiteral(R"([<>:"\\|?*\x01-\x1f])"));
    static const QRegularExpression reservedNames(
        QStringLiteral(R"(^(CON|PRN|AUX|NUL|COM[1-9\x{b9}\x{b2}\x{b3}]|LPT[1-9\x{b9}\x{b2}\x{b3}])$)"),
        QRegularExpression::CaseInsensitiveOption);
    return !name.endsWith(u'.') && !name.endsWith(u' ')
        && !name.contains(invalidCharacters)
        && !name.section(u'.', 0, 0).trimmed().contains(reservedNames);
#else
    return true;
#endif
}

bool entryExists(const QFileInfo &item)
{
    return item.exists() || item.isSymLink() || item.isJunction();
}

bool isWithinFolder(const QString &path, const QString &folder)
{
#ifdef Q_OS_WIN
    constexpr auto caseSensitivity = Qt::CaseInsensitive;
#else
    constexpr auto caseSensitivity = Qt::CaseSensitive;
#endif
    return path.compare(folder, caseSensitivity) == 0
        || path.startsWith(folder + u'/', caseSensitivity);
}

QString copyFolderContents(const QFileInfo &folder, const QString &destination, const QString &stagingName,
                           const CancellationCheck &canceled)
{
    std::error_code error;
    std::filesystem::directory_iterator entry(folder.filesystemAbsoluteFilePath(), error);
    const std::filesystem::directory_iterator end;
    for (; !error && entry != end && !canceled(); entry.increment(error)) {
        const QFileInfo item(entry->path());
        const QString name = item.fileName();
        const QString target = QDir(destination).filePath(name);
        QString failure;
        if (item.isSymLink() || item.isJunction()) {
            failure = QStringLiteral("Cannot copy linked item “%1”.").arg(item.filePath());
        } else if (item.isDir()) {
            if (name.compare(stagingName, Qt::CaseInsensitive) == 0)
                return QStringLiteral("A folder cannot be copied into itself.");
            if (!QDir(destination).mkdir(name))
                return QStringLiteral("Cannot create a copy of folder “%1”.").arg(item.filePath());
            failure = copyFolderContents(item, target, stagingName, canceled);
        } else if (item.isFile()) {
            const QString copyError = transferNetworkFile(item.absoluteFilePath(), target, false, canceled);
            if (!copyError.isEmpty())
                failure = QStringLiteral("%1 — %2").arg(item.filePath(), copyError);
        } else {
            failure = QStringLiteral("Cannot copy unsupported item “%1”.").arg(item.filePath());
        }
        if (!failure.isEmpty())
            return failure;
    }
    if (error)
        return QStringLiteral("Cannot read folder “%1” — %2").arg(folder.filePath(), QString::fromLocal8Bit(error.message()));
    return {};
}

QString copyFolder(const QFileInfo &folder, QDir destination, const CancellationCheck &canceled)
{
    const QString source = folder.canonicalFilePath();
    if (source.isEmpty())
        return QStringLiteral("The source folder is no longer available.");
    if (isWithinFolder(destination.absolutePath(), source))
        return QStringLiteral("A folder cannot be copied into itself.");

    // Publish the folder only after the entire copy succeeds.
    QTemporaryDir staging(destination.filePath(QStringLiteral(".vovacommander-copy-XXXXXX")));
    if (!staging.isValid() || !QDir(staging.path()).mkdir(QStringLiteral("contents")))
        return QStringLiteral("Cannot create a temporary folder in the destination.");

    const QString stagedFolder = staging.filePath(QStringLiteral("contents"));
    const QString error = copyFolderContents(QFileInfo(source), stagedFolder, QFileInfo(staging.path()).fileName(), canceled);
    if (!error.isEmpty() || canceled())
        return error;
    if (!destination.rename(stagedFolder, folder.fileName()))
        return QStringLiteral("Cannot place the copied folder in the destination.");
    return {};
}

bool removePermanently(const QString &path, const CancellationCheck &canceled)
{
    if (canceled())
        return false;

    const QFileInfo item(path);
#ifdef Q_OS_WIN
    if (item.isJunction() || (item.isSymbolicLink() && item.isDir()))
        return QDir().rmdir(path);
#endif
    if (item.isSymLink() || !item.isDir())
        return QFile::remove(path);

    for (const auto &child : QDirListing(path, QDirListing::IteratorFlag::IncludeHidden)) {
        if (!removePermanently(child.filePath(), canceled))
            return false;
    }
    return !canceled() && QDir().rmdir(path);
}

QString driveRoot(const QString &path)
{
#ifdef Q_OS_WIN
    const QString directory = QDir::fromNativeSeparators(path);
    if (directory.size() >= 3 && directory.at(1) == u':' && directory.at(2) == u'/')
        return directory.left(3).toUpper();
    return {};
#else
    return QDir::isAbsolutePath(path) ? QStringLiteral("/") : QString();
#endif
}

void reportFailures(QWidget *parent, const QString &title, const QStringList &failures)
{
    if (failures.isEmpty())
        return;

    QMessageBox dialog(QMessageBox::Warning, title,
                       QStringLiteral("Items that could not be processed: %1").arg(failures.size()),
                       QMessageBox::Ok, parent);
    dialog.setInformativeText(failures.constFirst());
    if (failures.size() > 1)
        dialog.setDetailedText(failures.join(u'\n'));
    dialog.exec();
}

}

CommanderWindow::CommanderWindow()
    : leftPanel_(new FilePanel(QStringLiteral("Left pane"), this)),
      rightPanel_(new FilePanel(QStringLiteral("Right pane"), this)),
      leftStack_(new QStackedWidget(this)),
      rightStack_(new QStackedWidget(this)),
      quickView_(new QuickView(this)),
      commandLine_(new CommandLine(this))
{
    setWindowTitle(QStringLiteral("Vova Commander v%1").arg(QApplication::applicationVersion()));
    resize(1100, 640);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    leftStack_->addWidget(leftPanel_);
    rightStack_->addWidget(rightPanel_);
    quickView_->hide();
    splitter->addWidget(leftStack_);
    splitter->addWidget(rightStack_);
    splitter->setChildrenCollapsible(false);
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);
    auto *center = new QWidget(this);
    auto *layout = new QVBoxLayout(center);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(splitter, 1);
    layout->addWidget(commandLine_);
    setCentralWidget(center);

    for (FilePanel *panel : {leftPanel_, rightPanel_}) {
        rememberDrivePath(panel->directory());
        connect(panel, &FilePanel::directoryChanged, this, &CommanderWindow::rememberDrivePath);
        connect(panel, &FilePanel::driveRequested, this, [this, panel](const QString &drive) {
            changeDrive(panel, drive);
        });
        connect(panel, &FilePanel::renameRequested, this, &CommanderWindow::renameItem);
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
        " border-radius: 4px; padding: 3px 8px; margin: 1px 2px; }"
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
    connect(renameAction_, &QAction::triggered, this, [this] { activePanel_->editItemName(); });
    viewAction_ = addCommand(QStringLiteral("F3 View"), Qt::Key_F3, [this] { openSelectedFile(false); });
    editAction_ = addCommand(QStringLiteral("F4 Edit"), Qt::Key_F4, [this] { openSelectedFile(true); });
    copyAction_ = addCommand(QStringLiteral("F5 Copy"), Qt::Key_F5, [this] { transferFiles(false); });
    moveAction_ = addCommand(QStringLiteral("F6 Move"), Qt::Key_F6, [this] { transferFiles(true); });
    addCommand(QStringLiteral("F7 New folder"), Qt::Key_F7, &CommanderWindow::createFolder);
    trashAction_ = addCommand(QStringLiteral("F8 Delete"), Qt::Key_F8, [this] { deleteItems(false); });
    addCommand(QStringLiteral("F9 Terminal"), Qt::Key_F9, [this] {
        const QString directory = activePanel_->directory();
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
    file->addAction(QStringLiteral("Exit"), this, &QWidget::close);
    auto *options = menuBar()->addMenu(QStringLiteral("Options"));
    options->addAction(QStringLiteral("Configure viewer, editor and terminal…"), this, [this] { FilePrograms::configure(this); });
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
    sortShortcut(Qt::Key_F4, FilePanel::SortColumn::Type);
    sortShortcut(Qt::Key_F5, FilePanel::SortColumn::Modified);
    sortShortcut(Qt::Key_F6, FilePanel::SortColumn::Size);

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
    new QShortcut(QKeySequence(Qt::ControlModifier | Qt::Key_U), this, this, &CommanderWindow::swapDirectories);
    new QShortcut(QKeySequence(Qt::AltModifier | Qt::Key_Left), this, [this] { activePanel_->stepHistory(-1); });
    new QShortcut(QKeySequence(Qt::AltModifier | Qt::Key_Right), this, [this] { activePanel_->stepHistory(1); });
    setActivePanel(leftPanel_);

    const QSettings settings = userSettings();
    for (FilePanel *panel : {leftPanel_, rightPanel_}) {
        const QString key = panel == leftPanel_ ? QStringLiteral("panes/left") : QStringLiteral("panes/right");
        connect(panel, &FilePanel::directoryChanged, this, [this, panel, key](const QString &directory) {
            userSettings().setValue(key, directory);
            if (panel == activePanel_)
                commandLine_->setDirectory(directory);
        });
        const QString previous = settings.value(key).toString();
        if (!previous.isEmpty() && (isNetworkPath(previous) || QFileInfo(previous).isDir()))
            panel->restoreDirectory(previous);
    }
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
    const QString other = oppositePanel(panel)->directory();
    const QString root = driveRoot(drive);
    const QString remembered = driveRoot(other) == root ? other : lastDrivePaths_.value(root);
    const QFileInfo folder(remembered);
    const bool useRemembered = isNetworkPath(remembered) || (folder.isDir() && folder.isReadable());
    if (!panel->openDirectory(useRemembered ? remembered : drive))
        return false;

    setActivePanel(panel);
    focusActivePanel();
    return true;
}

void CommanderWindow::openOppositeFolder(FilePanel *destination)
{
    const FilePanel *source = oppositePanel(destination);
    if (destination->openDirectory(source->directoryAtCursor())) {
        setActivePanel(destination);
        focusActivePanel();
    }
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
    const QString trimmed = command.trimmed();
#ifdef Q_OS_WIN
    static const QRegularExpression driveLetter(QStringLiteral("^[A-Za-z]:$"));
    if (driveLetter.match(trimmed).hasMatch()) {
        if (changeDrive(activePanel_, trimmed.toUpper() + u'/')) {
            commandLine_->acceptCommand(command);
            focusActivePanel();
        }
        return;
    }
#endif
    static const QRegularExpression cd(QStringLiteral(R"re(^cd\s+(?:/d\s+)?(?:"([^"]+)"|([^&|<>"]+))$)re"),
                                       QRegularExpression::CaseInsensitiveOption);
    const auto match = cd.match(trimmed);
    if (match.hasMatch()) {
        const QString path = match.captured(1).isEmpty() ? match.captured(2).trimmed() : match.captured(1);
        if (activePanel_->openDirectory(path)) {
            commandLine_->acceptCommand(command);
            focusActivePanel();
        }
        return;
    }
    const QString directory = activePanel_->directory();
    const auto launch = [command, directory](const auto &canceled) {
        return !canceled() && startShellCommand(command, directory);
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

void CommanderWindow::setActivePanel(FilePanel *panel)
{
    if (activePanel_ == panel)
        return;
    activePanel_ = panel;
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
    quickView_->showItem(activePanel_->currentItem());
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
    const bool singleFile = count == 1 && items.constFirst().isFile();
    renameAction_->setEnabled(count == 1);
    viewAction_->setEnabled(singleFile);
    editAction_->setEnabled(singleFile);
    copyAction_->setEnabled(count > 0);
    moveAction_->setEnabled(count > 0);
    trashAction_->setEnabled(count > 0 && QFile::supportsMoveToTrash());

}

void CommanderWindow::openSelectedFile(bool edit)
{
    const QList<QFileInfo> items = activePanel_->selectedItems();
    if (items.size() != 1 || !items.constFirst().isFile())
        return;

    const QFileInfo item = items.constFirst();
    const auto mode = edit ? FilePrograms::Mode::Edit : FilePrograms::Mode::View;
    const bool network = isNetworkPath(item.absoluteFilePath()) || isNetworkPath(FilePrograms::configuredProgram(mode));
    runFileTask(this, network, QStringLiteral("Opening file…"), [item, mode](const auto &canceled) {
        return QFileInfo(item.absoluteFilePath()).isFile() && !canceled() && FilePrograms::open(item, mode);
    }, [this, item, edit](bool opened) {
        if (!opened)
            QMessageBox::warning(this, edit ? QStringLiteral("Edit file") : QStringLiteral("View file"),
                                 QStringLiteral("Could not open “%1”. Check the program in Options.").arg(item.fileName()));
    });
}

void CommanderWindow::createAndEditFile()
{
    const QDir directory(activePanel_->directory());
    bool accepted = false;
    const QString title = QStringLiteral("Create or edit file");
    const QString name = QInputDialog::getText(this, title, QStringLiteral("File name"), QLineEdit::Normal, {}, &accepted);
    if (!accepted)
        return;
    if (!validName(name)) {
        QMessageBox::warning(this, title, QStringLiteral("Enter a valid file name."));
        return;
    }

    const QString path = directory.filePath(name);
    const bool network = isNetworkPath(path) || isNetworkPath(FilePrograms::configuredProgram(FilePrograms::Mode::Edit));
    runFileTask(this, network, QStringLiteral("Creating or editing file…"), [path](const auto &canceled) {
        QFileInfo item(path);
        if (!entryExists(item) && !canceled()) {
            QFile file(path);
            if (file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
                file.close();
            item.refresh();
        }
        return item.isFile() && !canceled() && FilePrograms::open(item, FilePrograms::Mode::Edit);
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
    dialog.resize(520, 520);
    auto *list = new QTreeWidget(&dialog);
    list->setHeaderLabels({QStringLiteral("Shortcut"), QStringLiteral("Action")});
    list->setRootIsDecorated(false);
    const auto add = [list](const QString &keys, const QString &description) {
        new QTreeWidgetItem(list, {keys, description});
    };
    add(QStringLiteral("Tab / Shift+Tab"), QStringLiteral("Switch file panes"));
    add(QStringLiteral("Enter / Backspace"), QStringLiteral("Open the current item / Go to the parent folder"));
    add(QStringLiteral("Alt+F1 / Alt+F2"), QStringLiteral("Select a drive for the left / right pane"));
    add(QStringLiteral("Alt+Left / Alt+Right"), QStringLiteral("Go back / forward in the active pane"));
    add(QStringLiteral("Ctrl+Left / Ctrl+Right"), QStringLiteral("Open the opposite pane's current or highlighted folder"));
    add(QStringLiteral("Ctrl+U"), QStringLiteral("Swap pane folders"));
    add(QStringLiteral("Alt+character"), QStringLiteral("Find files and folders by name. Use Up and Down to move between matches."));
    add(QStringLiteral("Ctrl+Down"), QStringLiteral("Show recent commands matching the typed prefix"));
    add(QStringLiteral("F1"), QStringLiteral("Show keyboard shortcuts"));
    add(QStringLiteral("F3 / F4"), QStringLiteral("View / Edit the selected file"));
    add(QStringLiteral("Ctrl+F3 / Ctrl+F4"), QStringLiteral("Sort files by name / extension"));
    add(QStringLiteral("Ctrl+F5 / Ctrl+F6"), QStringLiteral("Sort files by modification time / size"));
    add(QStringLiteral("Shift+F4"), QStringLiteral("Create or edit a named file"));
    add(QStringLiteral("F5"), QStringLiteral("Copy files and folders to the opposite pane"));
    add(QStringLiteral("F6"), QStringLiteral("Move files to the opposite pane"));
    add(QStringLiteral("Shift+F6"), QStringLiteral("Rename"));
    add(QStringLiteral("F7 / F8"), QStringLiteral("Create a folder / Move to the Recycle Bin"));
    add(QStringLiteral("Shift+Delete"), QStringLiteral("Permanently delete selected items"));
    add(QStringLiteral("F9"), QStringLiteral("Open a terminal"));
    add(QStringLiteral("Ctrl+N"), QStringLiteral("Copy full paths to the clipboard"));
    add(QStringLiteral("Ctrl+Q"), QStringLiteral("Toggle Quick View in the opposite pane"));
    add(QStringLiteral("Insert / Space"), QStringLiteral("Toggle selection (Space on a folder also counts its size)"));
    add(QStringLiteral("Shift+Up / Shift+Down"), QStringLiteral("Add the current row to the selection, then move"));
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

void CommanderWindow::transferFiles(bool move)
{
    const QList<QFileInfo> items = activePanel_->selectedItems();
    if (items.isEmpty())
        return;

    const FilePanel *otherPanel = oppositePanel(activePanel_);
    const QDir destination(otherPanel->directory());
    const QString title = move ? QStringLiteral("Move files") : QStringLiteral("Copy items");
    const QString source = activePanel_->directory();
    if (destination.absolutePath() == source) {
        QMessageBox::warning(this, title, QStringLiteral("Open a different destination folder in the opposite pane."));
        return;
    }

    const QString prompt = move ? QStringLiteral("Move %1 selected item(s) to\n%2?")
                                : QStringLiteral("Copy %1 selected item(s) to\n%2?");
    if (QMessageBox::question(this, title, prompt.arg(items.size()).arg(QDir::toNativeSeparators(destination.path())),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Yes)
        != QMessageBox::Yes) {
        return;
    }

    struct Result {
        bool validDestination = true;
        QStringList failures;
    };
    const bool network = isNetworkPath(source) || isNetworkPath(destination.absolutePath());
    const QString message = move ? QStringLiteral("Moving files…") : QStringLiteral("Copying items…");
    const auto work = [items, source, destination, move, network](const auto &canceled) {
        Result result;
        const QString sourcePath = QFileInfo(source).canonicalFilePath();
        const QString targetPath = QFileInfo(destination.absolutePath()).canonicalFilePath();
        result.validDestination = !targetPath.isEmpty() && QDir(targetPath).exists() && targetPath != sourcePath;
        if (!result.validDestination)
            return result;

        for (QFileInfo item : items) {
            if (canceled())
                break;
            item.refresh();
            const QString name = item.fileName();
            const QString target = destination.filePath(name);
            const bool copyDirectory = !move && item.isDir();
            if (item.isSymLink() || item.isJunction() || (!item.isFile() && !copyDirectory)) {
                const QString error = move ? QStringLiteral("Select a regular file to move.")
                                           : QStringLiteral("Select a regular file or folder to copy.");
                result.failures.append(QStringLiteral("%1 — %2").arg(name, error));
            } else if (entryExists(QFileInfo(target))) {
                result.failures.append(QStringLiteral("%1 — the destination already contains this name.").arg(name));
            } else if (copyDirectory) {
                const QString error = copyFolder(item, QDir(targetPath), canceled);
                if (!error.isEmpty())
                    result.failures.append(QStringLiteral("%1 — %2").arg(name, error));
            } else if (network) {
                const QString error = transferNetworkFile(item.absoluteFilePath(), target, move, canceled);
                if (!error.isEmpty())
                    result.failures.append(QStringLiteral("%1 — %2").arg(name, error));
            } else {
                QFile file(item.absoluteFilePath());
                if (!(move ? file.rename(target) : file.copy(target)))
                    result.failures.append(QStringLiteral("%1 — %2").arg(name, file.errorString()));
            }
        }
        return result;
    };
    const auto report = [this, title](const Result &result) {
        if (!result.validDestination) {
            QMessageBox::warning(this, title, QStringLiteral("Open a different destination folder in the opposite pane."));
            return;
        }
        reportFailures(this, title, result.failures);
    };
    const bool copyingFolders = !move && std::any_of(items.cbegin(), items.cend(), [](const QFileInfo &item) {
        return item.isDir();
    });
    if (copyingFolders && !network) {
        startTask<Result>(this, message, work, report, {}, {}, QStringLiteral("File operation"));
    } else {
        runFileTask(this, network, message, work, report, [this] { refreshNetworkPanels(); });
    }
}

void CommanderWindow::renameItem(const QFileInfo &item, const QString &name)
{
    if (name == item.fileName())
        return;

    if (!validName(name)) {
        QMessageBox::warning(this, QStringLiteral("Rename"), QStringLiteral("Enter a valid file or folder name."));
        return;
    }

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
    }, [this](const QString &error) {
        if (!error.isEmpty())
            QMessageBox::warning(this, QStringLiteral("Rename"), error);
    }, [this] { refreshNetworkPanels(); });
}

void CommanderWindow::createFolder()
{
    const QDir directory(activePanel_->directory());
    bool accepted = false;
    const QString name = QInputDialog::getText(this, QStringLiteral("New folder"), QStringLiteral("Folder name"),
                                               QLineEdit::Normal, {}, &accepted);
    if (!accepted)
        return;

    if (!validName(name)) {
        QMessageBox::warning(this, QStringLiteral("New folder"), QStringLiteral("Enter a valid folder name."));
        return;
    }
    runFileTask(this, isNetworkPath(directory.absolutePath()), QStringLiteral("Creating folder…"),
                [directory, name](const auto &canceled) { return !canceled() && directory.mkdir(name); },
                [this, name](bool created) {
        if (!created)
            QMessageBox::warning(this, QStringLiteral("New folder"), QStringLiteral("Could not create folder “%1”.").arg(name));
    }, [this] { refreshNetworkPanels(); });
}

void CommanderWindow::deleteItems(bool permanently)
{
    const QList<QFileInfo> items = activePanel_->selectedItems();
    if (items.isEmpty())
        return;

    const QString title = permanently ? QStringLiteral("Permanently delete") : QStringLiteral("Move to trash");
    const QString prompt = permanently
        ? QStringLiteral("Permanently delete %1 selected item(s)? This bypasses the Recycle Bin.")
        : QStringLiteral("Move %1 selected item(s) to the trash?");
    QMessageBox confirmation(
        QMessageBox::Question, title,
        prompt.arg(items.size()),
        QMessageBox::Yes | QMessageBox::Cancel, this);
    confirmation.setDefaultButton(QMessageBox::Yes);
    confirmation.setEscapeButton(QMessageBox::Cancel);
    QStringList names;
    for (const QFileInfo &item : items)
        names.append(item.fileName());
    confirmation.setInformativeText(names.constFirst());
    if (names.size() > 1)
        confirmation.setDetailedText(names.join(u'\n'));
    if (confirmation.exec() != QMessageBox::Yes)
        return;

    const auto remove = [items, permanently](const CancellationCheck &canceled) {
        QStringList failures;
        for (const QFileInfo &item : items) {
            if (canceled())
                break;
            QFile file(item.absoluteFilePath());
            if (permanently) {
                if (!removePermanently(file.fileName(), canceled))
                    failures.append(QStringLiteral("%1 could not be deleted completely.").arg(item.fileName()));
            } else if (!file.moveToTrash()) {
                failures.append(QStringLiteral("%1 — %2").arg(item.fileName(), file.errorString()));
            }
        }
        return failures;
    };
    const auto report = [this, title](const QStringList &failures) {
        reportFailures(this, title, failures);
    };
    const bool network = isNetworkPath(activePanel_->directory());
    if (permanently && !network) {
        startTask<QStringList>(this, {}, remove, report);
    } else {
        runFileTask(this, network, permanently ? QStringLiteral("Deleting items…")
                                              : QStringLiteral("Moving items to the trash…"),
                    remove, report, [this] { refreshNetworkPanels(); });
    }
}

void CommanderWindow::refreshNetworkPanels()
{
    leftPanel_->refreshNetworkDirectory();
    rightPanel_->refreshNetworkDirectory();
}
