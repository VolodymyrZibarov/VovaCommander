#include "CommanderWindow.h"

#include "CommandLine.h"
#include "FilePanel.h"
#include "FilePrograms.h"
#include "QuickView.h"
#include "Terminal.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QInputDialog>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QRegularExpression>
#include <QShortcut>
#include <QSplitter>
#include <QStackedWidget>
#include <QStatusBar>
#include <QToolBar>
#include <QTreeWidget>
#include <QVBoxLayout>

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
                       QObject::tr("%n item(s) could not be processed.", nullptr, failures.size()),
                       QMessageBox::Ok, parent);
    dialog.setInformativeText(failures.constFirst());
    if (failures.size() > 1)
        dialog.setDetailedText(failures.join(u'\n'));
    dialog.exec();
}

}

CommanderWindow::CommanderWindow()
    : leftPanel_(new FilePanel(tr("Left pane"), this)),
      rightPanel_(new FilePanel(tr("Right pane"), this)),
      leftStack_(new QStackedWidget(this)),
      rightStack_(new QStackedWidget(this)),
      quickView_(new QuickView(this)),
      commandLine_(new CommandLine(this)),
      selectionSummary_(new QLabel(this))
{
    setWindowTitle(QStringLiteral("VovaCommander"));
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
        connect(panel, &FilePanel::commandTextEntered, this, [this, panel](const QString &text) {
            setActivePanel(panel);
            commandLine_->typeText(text);
        });
    }
    connect(commandLine_, &CommandLine::runRequested, this, &CommanderWindow::runCommand);
    connect(commandLine_, &CommandLine::returnToPanelRequested, this, &CommanderWindow::focusActivePanel);

    auto *commands = new QToolBar(tr("File commands"), this);
    commands->setMovable(false);
    commands->setFloatable(false);
    commands->setContextMenuPolicy(Qt::PreventContextMenu);
    addToolBar(Qt::BottomToolBarArea, commands);

    auto addCommand = [this, commands](const QString &label, QKeyCombination key, auto handler) {
        QAction *action = commands->addAction(label);
        action->setShortcut(QKeySequence(key));
        connect(action, &QAction::triggered, this, handler);
        return action;
    };
    renameAction_ = new QAction(tr("Rename"), this);
    renameAction_->setShortcut(QKeySequence(Qt::ShiftModifier | Qt::Key_F6));
    addAction(renameAction_);
    connect(renameAction_, &QAction::triggered, this, &CommanderWindow::renameItem);
    viewAction_ = addCommand(tr("F3 View"), Qt::Key_F3, [this] { openSelectedFile(false); });
    editAction_ = addCommand(tr("F4 Edit"), Qt::Key_F4, [this] { openSelectedFile(true); });
    copyAction_ = addCommand(tr("F5 Copy"), Qt::Key_F5, [this] { transferFiles(false); });
    moveAction_ = addCommand(tr("F6 Move"), Qt::Key_F6, [this] { transferFiles(true); });
    addCommand(tr("F7 New folder"), Qt::Key_F7, &CommanderWindow::createFolder);
    trashAction_ = addCommand(tr("F8 Delete"), Qt::Key_F8, &CommanderWindow::trashItems);
    addCommand(tr("F9 Terminal"), Qt::Key_F9, [this] {
        if (!openTerminal(activePanel_->directory()))
            QMessageBox::warning(this, tr("Open terminal"), tr("Could not start a terminal in the active folder."));
    });
    statusBar()->showMessage(tr("Tab switches panes"));
    statusBar()->addPermanentWidget(selectionSummary_);
    auto *file = menuBar()->addMenu(tr("File"));
    file->addAction(tr("Exit"), this, &QWidget::close);
    auto *options = menuBar()->addMenu(tr("Options"));
    options->addAction(tr("Configure viewer and editor…"), this, [this] { FilePrograms::configure(this); });
    auto *help = menuBar()->addMenu(tr("Help"));
    auto *shortcuts = help->addAction(tr("Shortcuts"), this, &CommanderWindow::showShortcuts);
    shortcuts->setShortcut(QKeySequence(Qt::Key_F1));
    help->addAction(tr("About VovaCommander"), this, [this] {
        QMessageBox::about(this, tr("About VovaCommander"),
                           tr("VovaCommander %1\n\nA two-pane file manager.\nReleased under the MIT License.")
                               .arg(QApplication::applicationVersion()));
    });
    help->addAction(tr("About Qt"), this, [this] { QMessageBox::aboutQt(this); });
    new QShortcut(QKeySequence(Qt::ControlModifier | Qt::Key_N), this, this, &CommanderWindow::copySelectedPaths);
    new QShortcut(QKeySequence(Qt::ShiftModifier | Qt::Key_F4), this, this, &CommanderWindow::createAndEditFile);
    new QShortcut(QKeySequence(Qt::ControlModifier | Qt::Key_Q), this, this, &CommanderWindow::toggleQuickView);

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
    setActivePanel(leftPanel_);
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
    if (!panel->openDirectory(folder.isDir() && folder.isReadable() ? remembered : drive))
        return false;

    setActivePanel(panel);
    focusActivePanel();
    return true;
}

void CommanderWindow::openOppositeFolder(FilePanel *destination)
{
    const FilePanel *source = oppositePanel(destination);
    const QFileInfo item = source->currentItem();
    const bool hasFolder = item.isDir() || item.isJunction()
        || (item.isSymLink() && QFileInfo(item.symLinkTarget()).isDir());
    if (destination->openDirectory(hasFolder ? item.absoluteFilePath() : source->directory())) {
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
#ifdef Q_OS_WIN
    static const QRegularExpression driveLetter(QStringLiteral("^[A-Za-z]:$"));
    const QString trimmed = command.trimmed();
    if (driveLetter.match(trimmed).hasMatch()) {
        if (changeDrive(activePanel_, trimmed.toUpper() + u'/')) {
            commandLine_->acceptCommand();
            focusActivePanel();
        }
        return;
    }
#endif
    if (startShellCommand(command, activePanel_->directory()))
        commandLine_->acceptCommand();
    else
        QMessageBox::warning(this, tr("Run command"), tr("Could not start a command in the active folder."));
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

    const QList<QFileInfo> marked = activePanel_->markedItems();
    qint64 size = 0;
    for (const QFileInfo &item : marked) {
        if (item.isFile())
            size += item.size();
    }
    selectionSummary_->setText(marked.isEmpty() ? QString()
        : tr("%n selected, %1 in files", nullptr, marked.size()).arg(QLocale().formattedDataSize(size)));
    selectionSummary_->setVisible(!marked.isEmpty());
}

void CommanderWindow::openSelectedFile(bool edit)
{
    const QList<QFileInfo> items = activePanel_->selectedItems();
    if (items.size() != 1 || !QFileInfo(items.constFirst().absoluteFilePath()).isFile())
        return;

    if (!FilePrograms::open(items.constFirst(), edit ? FilePrograms::Mode::Edit : FilePrograms::Mode::View)) {
        QMessageBox::warning(this, edit ? tr("Edit file") : tr("View file"),
                             tr("Could not open “%1”. Check the program in Options.")
                                 .arg(items.constFirst().fileName()));
    }
}

void CommanderWindow::createAndEditFile()
{
    const QDir directory(activePanel_->directory());
    bool accepted = false;
    const QString title = tr("Create or edit file");
    const QString name = QInputDialog::getText(this, title, tr("File name"), QLineEdit::Normal, {}, &accepted);
    if (!accepted)
        return;
    if (!validName(name)) {
        QMessageBox::warning(this, title, tr("Enter a valid file name."));
        return;
    }

    QFileInfo item(directory.filePath(name));
    if (!entryExists(item)) {
        QFile file(item.absoluteFilePath());
        if (file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
            file.close();
        item.refresh();
    }
    if (!item.isFile() || !FilePrograms::open(item, FilePrograms::Mode::Edit))
        QMessageBox::warning(this, title, tr("Could not create or edit “%1”.").arg(name));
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
    dialog.setWindowTitle(tr("Keyboard shortcuts"));
    dialog.resize(520, 520);
    auto *list = new QTreeWidget(&dialog);
    list->setHeaderLabels({tr("Shortcut"), tr("Action")});
    list->setRootIsDecorated(false);
    const auto add = [list](const QString &keys, const QString &description) {
        new QTreeWidgetItem(list, {keys, description});
    };
    add(tr("Tab / Shift+Tab"), tr("Switch file panes"));
    add(tr("Enter / Backspace"), tr("Open the current item / Go to the parent folder"));
    add(tr("Alt+F1 / Alt+F2"), tr("Select a drive for the left / right pane"));
    add(tr("Ctrl+Left / Ctrl+Right"), tr("Open the opposite pane's folder or highlighted subfolder"));
    add(tr("Ctrl+U"), tr("Swap pane folders"));
    add(tr("Alt+character"), tr("Filter files and folders by name"));
    add(tr("F1"), tr("Show keyboard shortcuts"));
    add(tr("F3 / F4"), tr("View / Edit the selected file"));
    add(tr("Shift+F4"), tr("Create or edit a named file"));
    add(tr("F5 / F6"), tr("Copy / Move files to the opposite pane"));
    add(tr("Shift+F6"), tr("Rename"));
    add(tr("F7 / F8"), tr("Create a folder / Move to the Recycle Bin"));
    add(tr("F9"), tr("Open a terminal"));
    add(tr("Ctrl+N"), tr("Copy full paths to the clipboard"));
    add(tr("Ctrl+Q"), tr("Toggle Quick View in the opposite pane"));
    add(tr("Insert / Space"), tr("Toggle selection (Space on a folder also counts its size)"));
    add(tr("Shift+Up / Shift+Down"), tr("Extend the selection"));
    add(tr("Escape"), tr("Return from the command line, path editor, or filter"));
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
    const QString title = move ? tr("Move files") : tr("Copy files");
    const QString sourcePath = QFileInfo(activePanel_->directory()).canonicalFilePath();
    const QString targetPath = QFileInfo(destination.absolutePath()).canonicalFilePath();
    if (targetPath.isEmpty() || targetPath == sourcePath) {
        QMessageBox::warning(this, title, tr("Open a different destination folder in the opposite pane."));
        return;
    }

    const QString prompt = move ? tr("Move %n selected item(s) to\n%1?", nullptr, items.size())
                                : tr("Copy %n selected item(s) to\n%1?", nullptr, items.size());
    if (QMessageBox::question(this, title, prompt.arg(QDir::toNativeSeparators(destination.path())),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel)
        != QMessageBox::Yes) {
        return;
    }

    QStringList failures;
    for (QFileInfo item : items) {
        item.refresh();
        const QString name = item.fileName();
        const QString target = destination.filePath(name);
        if (!item.isFile() || item.isSymLink()) {
            failures.append(tr("%1 — select a regular file to transfer.").arg(name));
        } else if (entryExists(QFileInfo(target))) {
            failures.append(tr("%1 — the destination already contains this name.").arg(name));
        } else {
            QFile file(item.absoluteFilePath());
            const bool succeeded = move ? file.rename(target) : file.copy(target);
            if (!succeeded)
                failures.append(tr("%1 — %2").arg(name, file.errorString()));
        }
    }

    const qsizetype completed = items.size() - failures.size();
    statusBar()->showMessage(move ? tr("Moved %n file(s)", nullptr, completed)
                                  : tr("Copied %n file(s)", nullptr, completed), 5000);
    reportFailures(this, title, failures);
}

void CommanderWindow::renameItem()
{
    const QList<QFileInfo> items = activePanel_->selectedItems();
    if (items.size() != 1)
        return;

    const QFileInfo item = items.constFirst();
    bool accepted = false;
    const QString name = QInputDialog::getText(this, tr("Rename"), tr("New name"),
                                               QLineEdit::Normal, item.fileName(), &accepted);
    if (!accepted || name == item.fileName())
        return;

    if (!validName(name)) {
        QMessageBox::warning(this, tr("Rename"), tr("Enter a valid file or folder name."));
        return;
    }

    QDir folder = item.absoluteDir();
    const QFileInfo target(folder.filePath(name));
    const bool caseOnly = name.compare(item.fileName(), Qt::CaseInsensitive) == 0
        && !item.canonicalFilePath().isEmpty()
        && target.canonicalFilePath() == item.canonicalFilePath();
    if (entryExists(target) && !caseOnly) {
        QMessageBox::warning(this, tr("Rename"), tr("The folder already contains the name “%1”.").arg(name));
        return;
    }

    if (!folder.rename(item.fileName(), name))
        QMessageBox::warning(this, tr("Rename"), tr("Could not rename “%1”.").arg(item.fileName()));
}

void CommanderWindow::createFolder()
{
    const QDir directory(activePanel_->directory());
    bool accepted = false;
    const QString name = QInputDialog::getText(this, tr("New folder"), tr("Folder name"),
                                               QLineEdit::Normal, {}, &accepted);
    if (!accepted)
        return;

    if (!validName(name)) {
        QMessageBox::warning(this, tr("New folder"), tr("Enter a valid folder name."));
    } else if (!directory.mkdir(name)) {
        QMessageBox::warning(this, tr("New folder"), tr("Could not create folder “%1”.").arg(name));
    }
}

void CommanderWindow::trashItems()
{
    const QList<QFileInfo> items = activePanel_->selectedItems();
    if (items.isEmpty())
        return;

    const QString title = tr("Move to trash");
    QMessageBox confirmation(
        QMessageBox::Question, title,
        tr("Move %n selected item(s) to the trash?", nullptr, items.size()),
        QMessageBox::Yes | QMessageBox::Cancel, this);
    confirmation.setDefaultButton(QMessageBox::Cancel);
    QStringList names;
    for (const QFileInfo &item : items)
        names.append(item.fileName());
    confirmation.setInformativeText(names.constFirst());
    if (names.size() > 1)
        confirmation.setDetailedText(names.join(u'\n'));
    if (confirmation.exec() != QMessageBox::Yes)
        return;

    QStringList failures;
    for (const QFileInfo &item : items) {
        QFile file(item.absoluteFilePath());
        if (!file.moveToTrash())
            failures.append(tr("%1 — %2").arg(item.fileName(), file.errorString()));
    }
    const qsizetype completed = items.size() - failures.size();
    statusBar()->showMessage(tr("Moved %n item(s) to the trash", nullptr, completed), 5000);
    reportFailures(this, title, failures);
}
