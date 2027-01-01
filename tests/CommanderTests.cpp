#include "CommanderWindow.h"
#include "FileNames.h"
#include "SpaceAnalyzer.h"
#include "SpaceTree.h"
#include "SpacePixels.h"
#include <QToolTip>
#include <QHelpEvent>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#elif defined(Q_OS_LINUX)
#include <sys/stat.h>
#endif
#include "CommandLine.h"
#include "LineEditSelection.h"
#include "AppFonts.h"
#include "AppColors.h"
#include <QFontInfo>
#include "FileCompare.h"
#include "FilePrograms.h"
#include <QTableView>
#include <QScopeGuard>
#include <QMessageBox>
#include <QTabWidget>
#include "DirectoryScan.h"
#include "DriveBar.h"
#ifdef Q_OS_LINUX
#include "LinuxNetwork.h"
#include <QListWidget>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include "FilePanel.h"
#include "FileTransfer.h"
#include "FileOperations_p.h"
#include "FileConflicts.h"
#include "FileAttributes.h"
#include "FileSize.h"
#include "OperationQueue.h"
#include "MultiRename.h"
#include "UserSettings.h"
#include "ZipBrowser.h"

#include <QClipboard>
#include <QAbstractProxyModel>
#include <QCompleter>
#include <QMimeData>
#include <QDesktopServices>
#include <QUrl>
#include <QDialog>
#include <QCheckBox>
#include <QComboBox>
#include <QProgressDialog>
#include <QInputDialog>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QFutureWatcher>
#include <QProcess>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <filesystem>
#include <QMenuBar>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileSystemModel>
#include <QFrame>
#include <QMenu>
#include <QToolButton>
#include <QPushButton>
#include <QStandardPaths>
#include <QShortcut>
#include <QSignalSpy>
#include <QSplitter>
#include <QStyleHints>
#include <QStorageInfo>
#include <QTemporaryDir>
#include <QHeaderView>
#include <QTest>
#include <QTreeView>
#include <QTreeWidget>
#include <QTimer>

class CommanderTests : public QObject
{
    Q_OBJECT
    QTemporaryDir settings_;
    LineEditSelection selection_;
#ifdef Q_OS_LINUX
    QUrl openedUrl_;
    Q_INVOKABLE void recordOpen(const QUrl &url) { openedUrl_ = url; }
#endif

    static void capture(QWidget *widget, const QString &name)
    {
        const auto path = qEnvironmentVariable("COMMANDER_CAPTURE_DIR");
        if (!path.isEmpty())
            widget->grab().save(QDir(path).filePath(name + ".png"));
    }

#ifdef Q_OS_LINUX
    static void connectToServer(const QWidget &window)
    {
        for (auto *action : window.findChildren<QAction *>())
            if (action->text() == "Connect to server...")
                action->trigger();
    }
#endif

    static bool applyMask(QTreeView *view, Qt::Key key, const QString &mask, bool accept = true)
    {
        bool handled = false;
        QTimer poll;
        connect(&poll, &QTimer::timeout, &poll, [&] {
            auto *prompt = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            if (!prompt)
                return;
            poll.stop();
            prompt->setTextValue(mask);
            capture(prompt, key == Qt::Key_Plus ? "wildcard-select" : "wildcard-deselect");
            handled = true;
            if (accept)
                prompt->accept();
            else
                prompt->reject();
        });
        QTimer::singleShot(5000, &poll, [] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                dialog->reject();
        });
        poll.start(15);
        QTest::keyClick(view, key, Qt::KeypadModifier);
        return handled;
    }

    static void answerOperation(QTimer &timer, QStringList &answers)
    {
        QObject::connect(&timer, &QTimer::timeout, &timer, [&answers] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog || answers.isEmpty())
                return;
            if (dialog->windowTitle() == "Skipped files" && answers.first() == "Summary") {
                answers.removeFirst();
                dialog->accept();
                return;
            }
            for (auto *button : dialog->findChildren<QPushButton *>()) {
                // A closed prompt can still be a child of the progress dialog
                // until Qt processes its deferred deletion.
                if (button->window() != dialog || !button->isVisible() || !button->isEnabled()
                    || !button->text().startsWith(answers.first() + " ("))
                    continue;
                const QString name = dialog->windowTitle() == "Move read-only file" ? "read-only-move"
                    : dialog->windowTitle() == "Remove read-only file" ? "read-only-remove"
                    : dialog->windowTitle() == "Overwrite read-only file" ? "read-only-copy"
                    : dialog->windowTitle().startsWith("Follow") ? "links" : "operation-error";
                capture(dialog, name);
                dialog->resize(430, 210);
                capture(dialog, name + "-small");
                answers.removeFirst();
                button->click();
                return;
            }
        });
        timer.start(15);
    }

private slots:
    void initTestCase()
    {
        QVERIFY(settings_.isValid());
        QApplication::setApplicationVersion(QStringLiteral(VOVACOMMANDER_VERSION));
        qApp->installEventFilter(&selection_);
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
    }

#ifdef Q_OS_WIN
    void scanSkipsLinkedFolders()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkdir("tree"));
        QVERIFY(root.mkdir("outside"));
        const auto link = root.filePath("tree/link");
        const auto target = root.filePath("outside");
        QCOMPARE(QProcess::execute("cmd.exe", {"/d", "/c", "mklink", "/J",
                                               QDir::toNativeSeparators(link),
                                               QDir::toNativeSeparators(target)}), 0);
        const auto scan = [&](ScanLinks links) {
            return scanDirectory(root.filePath("tree"), [] { return false; }, links);
        };
        QVERIFY(!scan(ScanLinks::Skip).externalLinks);
        QVERIFY(scan(ScanLinks::DetectExternal).externalLinks);
        QCOMPARE(scan(ScanLinks::FollowExternal).folders, 1);
        QFile outside(root.filePath("outside/data"));
        QVERIFY(outside.open(QIODevice::WriteOnly));
        QVERIFY(outside.resize(12345));
        outside.close();
        SpaceTree tree;
        tree.scan(root.filePath("tree"), std::atomic_bool(false));
        QCOMPARE(tree.root.bytes, 0);
        QVERIFY(outside.remove());
        QVERIFY(root.rmdir("outside"));
        const auto stats = scan(ScanLinks::Skip);
        QVERIFY(!stats.incomplete);
        QCOMPARE(stats.folders, 0);
        QCOMPARE(stats.files, 0);
        QVERIFY(root.rmdir("tree/link"));
    }

    void spaceDriveRoot()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QString drive;
        for (int letter = 'Z'; letter >= 'T'; --letter) {
            const auto candidate = QString(QChar(letter)) + ":";
            if (QProcess::execute("subst.exe", {candidate, QDir::toNativeSeparators(temp.path())}) == 0) {
                drive = candidate;
                break;
            }
        }
        if (drive.isEmpty())
            QSKIP("No temporary drive available");
        const auto unmap = qScopeGuard([&] { QProcess::execute("subst.exe", {drive, "/D"}); });
        SpaceAnalyzer dialog(drive + "/", nullptr);
        dialog.show();
        auto *map = dialog.findChild<QWidget *>("spaceMap");
        QVERIFY(map);
        QTRY_VERIFY(map->isEnabled());
        capture(&dialog, "space-drive");
        const auto hover = [&](int x) {
            QPoint point(x, map->height()/2);
            QHelpEvent event(QEvent::ToolTip, point, map->mapToGlobal(point));
            QApplication::sendEvent(map, &event);
            const auto text = QToolTip::text();
            QToolTip::hideText();
            return text;
        };
        SpaceTree driveInfo;
        driveInfo.scan(drive + "/", std::atomic_bool(false));
        QVERIFY(driveInfo.wholeDrive());
        if (driveInfo.unknown() * map->width() < driveInfo.capacity ||
            driveInfo.free * map->width() < driveInfo.capacity)
            QSKIP("Drive has less than one pixel of used or free space");
        QVERIFY(hover(0).isEmpty());
        QVERIFY(hover(map->width()-1).isEmpty());
        const auto image = map->grab().toImage();
        QVERIFY(image.pixelColor(2, 100) != image.pixelColor(image.width()-3, 100));
    }

    void spaceFolderLinks()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkdir("tree"));
        QVERIFY(root.mkdir("outside"));
        QFile file(root.filePath("outside/data"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("12345"), 5);
        file.close();
        QCOMPARE(QProcess::execute("cmd.exe", {"/d", "/c", "mklink", "/J",
                                               QDir::toNativeSeparators(root.filePath("tree/link")),
                                               QDir::toNativeSeparators(root.filePath("outside"))}), 0);
        const auto cleanup = qScopeGuard([&] {
            root.rmdir("tree/link");
            userSettings().remove(folderSizeLinksKey);
        });
        userSettings().remove(folderSizeLinksKey);
        userSettings().setValue("panes/left", root.path());
        userSettings().setValue("panes/right", root.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), root.path());
        panel->focusCreatedFolder(root.path(), "tree");
        QTRY_COMPARE(panel->currentItem().fileName(), "tree");
        int prompts = 0;
        bool include = true;
        bool remember = false;
        QTimer poll;
        connect(&poll, &QTimer::timeout, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                return;
            ++prompts;
            const auto close = qScopeGuard([&] { box->button(include ? QMessageBox::Yes : QMessageBox::No)->click(); });
            QVERIFY(box->checkBox());
            QVERIFY(!box->checkBox()->isChecked());
            QCOMPARE(box->defaultButton(), box->button(QMessageBox::No));
            box->checkBox()->setChecked(remember);
            capture(box, "folder-links");
        });
        poll.start(15);
        const auto measure = [&](const QString &expected, int count) {
            QKeyEvent space(QEvent::KeyPress, Qt::Key_Space, Qt::NoModifier);
            QApplication::sendEvent(view, &space);
            QVERIFY(!panel->findChild<QProgressDialog *>());
            QTRY_COMPARE(view->currentIndex().siblingAtColumn(2).data().toString(), expected);
            QCOMPARE(prompts, count);
            QTest::keyClick(view, Qt::Key_Space);
            QVERIFY(panel->markedItems().isEmpty());
        };
        measure("5", 1);
        remember = true;
        measure("5", 2);
        QCOMPARE(userSettings().value(folderSizeLinksKey).toString(), "include");
        measure("5", 2);
        QTimer::singleShot(50, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            const auto close = qScopeGuard([dialog] { dialog->accept(); });
            auto *links = dialog->findChild<QComboBox *>();
            QVERIFY(links);
            QCOMPARE(links->currentData().toString(), "include");
            capture(dialog, "folder-settings");
            links->setCurrentIndex(0);
            dialog->resize(740, 270);
            capture(dialog, "folder-settings-large");
        });
        FilePrograms::configure(&window);
        QCOMPARE(userSettings().value(folderSizeLinksKey).toString(), "ask");
        include = false;
        measure("0", 3);
        QCOMPARE(userSettings().value(folderSizeLinksKey).toString(), "exclude");
        measure("0", 3);
    }

    void quickViewUnreadableFolders()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkpath("tree/Restricted"));
        const QString nested = "tree/branch/long directory name for horizontal scrolling/Restricted";
        QVERIFY(root.mkpath(nested));
        QVERIFY(QFile(root.filePath("tree/visible.txt")).open(QIODevice::WriteOnly));
        QProcess who;
        who.start(QStringLiteral("whoami.exe"), QStringList{});
        QVERIFY(who.waitForFinished());
        QCOMPARE(who.exitCode(), 0);
        const auto account = QString::fromLocal8Bit(who.readAllStandardOutput()).trimmed();
        QVERIFY(!account.isEmpty());
        const QStringList paths{QDir::toNativeSeparators(root.filePath("tree/Restricted")),
                                QDir::toNativeSeparators(root.filePath(nested))};
        const auto restore = qScopeGuard([&] {
            for (const auto &path : paths)
                QProcess::execute("icacls.exe", {path, "/remove:d", account});
        });
        for (const auto &path : paths)
            QCOMPARE(QProcess::execute("icacls.exe", {path, "/deny", account + ":(RD)"}), 0);
        userSettings().setValue("panes/left", root.path());
        userSettings().setValue("panes/right", root.path());
        userSettings().remove("window/size");
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), root.path());
        panel->focusCreatedFolder(root.path(), "tree");
        QTRY_COMPARE(panel->currentItem().fileName(), "tree");
        auto *preview = window.findChild<QPlainTextEdit *>();
        QVERIFY(preview);
        QTest::keyClick(view, Qt::Key_Q, Qt::ControlModifier);
        QTRY_VERIFY(preview->toPlainText().contains("Unreadable folders (2)"));
        QTRY_VERIFY(!preview->toPlainText().contains("Counting folder contents"));
        const auto lines = preview->toPlainText().split('\n');
        QVERIFY(lines.contains("Files: 1"));
        for (const auto &path : paths)
            QCOMPARE(lines.count(path), 1);
        QCOMPARE(preview->lineWrapMode(), QPlainTextEdit::NoWrap);
        QTRY_VERIFY(preview->horizontalScrollBar()->maximum() > 0);
        capture(&window, "unreadable-folders");
        window.resize(880, 540);
        auto *scroll = preview->horizontalScrollBar();
        scroll->setValue(scroll->maximum());
        capture(&window, "unreadable-folders-small");
    }

    void unreadableDirectory()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString denied = temp.filePath("Restricted folder");
        QVERIFY(QDir().mkdir(denied));
        QFile child(QDir(denied).filePath("inside.txt"));
        QVERIFY(child.open(QIODevice::WriteOnly));
        child.close();
        QProcess who;
        who.start(QStringLiteral("whoami.exe"), QStringList{});
        QVERIFY(who.waitForFinished());
        QCOMPARE(who.exitCode(), 0);
        const QString account = QString::fromLocal8Bit(who.readAllStandardOutput()).trimmed();
        QVERIFY(!account.isEmpty());
        const QString native = QDir::toNativeSeparators(denied);
        const auto restoreAccess = qScopeGuard([&] {
            QProcess::execute(QStringLiteral("icacls.exe"), {native, "/remove:d", account});
        });
        QCOMPARE(QProcess::execute(QStringLiteral("icacls.exe"), {native, "/deny", account + ":(RD)"}), 0);
        std::error_code error;
        std::filesystem::directory_iterator probe(QFileInfo(denied).filesystemAbsoluteFilePath(), error);
        QVERIFY(error);

        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", temp.path());
        userSettings().setValue("navigation/showFolderReadWarnings", true);
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), temp.path());
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 2);
        panel->focusCreatedFolder(temp.path(), "Restricted folder");
        QTRY_COMPARE(panel->currentItem().fileName(), QString("Restricted folder"));
        bool warned = false;
        QTimer poll;
        connect(&poll, &QTimer::timeout, &poll, [&] {
            auto *warning = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!warning)
                return;
            poll.stop();
            const auto close = qScopeGuard([warning] { warning->accept(); });
            QVERIFY(warning->text().contains("Restricted folder"));
            QVERIFY(warning->checkBox());
            capture(&window, "read-failed");
            capture(warning, "read-warning");
            warning->checkBox()->setChecked(true);
            warned = true;
        });
        poll.start(15);
        QTest::keyClick(view, Qt::Key_Return);
        QTRY_VERIFY(warned);
        QTRY_COMPARE(panel->directory(), denied);
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 2);
        const auto parent = view->model()->index(0, 0, view->rootIndex());
        const auto failure = view->model()->index(1, 0, view->rootIndex());
        QCOMPARE(parent.data().toString(), QString("[..]"));
        QCOMPARE(failure.data().toString(), QString("<read failed>"));
        QVERIFY(!(failure.flags() & Qt::ItemIsSelectable));
        QVERIFY(!failure.data(Qt::ToolTipRole).toString().isEmpty());
        QTRY_COMPARE(panel->findChild<QLabel *>("paneTotals")->text(), "Files 0/0    Folders 0/0    Bytes 0 / 0");
        QVERIFY(!userSettings().value("navigation/showFolderReadWarnings").toBool());
        QTRY_VERIFY(window.isActiveWindow());
        QTest::keyClick(view, Qt::Key_End);
        QVERIFY(panel->selectedItems().isEmpty());
        QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
        QVERIFY(panel->markedItems().isEmpty());
        QTest::keyClick(view, Qt::Key_End);
        QCOMPARE(view->currentIndex().row(), 1);
        QTest::keyClick(view, Qt::Key_Return);
        QTRY_COMPARE(view->currentIndex().row(), 0);
        QVERIFY(!QApplication::activeModalWidget());
        QTest::keyClick(view, Qt::Key_Home);
        QTest::keyClick(view, Qt::Key_Return);
        QTRY_COMPARE(panel->directory(), temp.path());
        QTRY_COMPARE(panel->currentItem().fileName(), QString("Restricted folder"));
        QTest::keyClick(view, Qt::Key_Return);
        QTRY_COMPARE(panel->directory(), denied);
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 2);
        QVERIFY(!QApplication::activeModalWidget());
        window.resize(880, 540);
        capture(&window, "read-failed-small");

        QCOMPARE(QProcess::execute(QStringLiteral("icacls.exe"), {native, "/remove:d", account}), 0);
        QTest::keyClick(view, Qt::Key_R, Qt::ControlModifier);
        QTRY_COMPARE(view->model()->index(1, 0, view->rootIndex()).data().toString(), QString("inside"));
        QTRY_COMPARE(panel->findChild<QLabel *>("paneTotals")->text(), "Files 0/1    Folders 0/0    Bytes 0 / 0");
        capture(&window, "read-recovered-small");
        QAction *settings = nullptr;
        for (auto *action : window.findChildren<QAction *>()) {
            if (action->text() == "Settings") {
                settings = action;
                break;
            }
        }
        QVERIFY(settings && settings->text() == "Settings");
        bool reenabled = false;
        QTimer settingsPoll;
        connect(&settingsPoll, &QTimer::timeout, &settingsPoll, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            settingsPoll.stop();
            const auto close = qScopeGuard([dialog] { dialog->accept(); });
            auto *check = dialog->findChild<QCheckBox *>();
            QVERIFY(check && check->text() == "Show folder read warnings");
            QVERIFY(!check->isChecked());
            capture(dialog, "read-warning-settings");
            check->setChecked(true);
            reenabled = true;
        });
        settingsPoll.start(15);
        settings->trigger();
        QVERIFY(reenabled);
        QVERIFY(userSettings().value("navigation/showFolderReadWarnings").toBool());
        userSettings().remove("navigation/showFolderReadWarnings");
    }
#endif

    void activePaneLayout()
    {
        const QString requestedScheme = qEnvironmentVariable("COMMANDER_TEST_PANE_SCHEME");
        if (requestedScheme == "light" || requestedScheme == "dark")
            qApp->styleHints()->setColorScheme(requestedScheme == "dark" ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
        const auto restoreScheme = qScopeGuard([requestedScheme] {
            if (!requestedScheme.isEmpty())
                qApp->styleHints()->unsetColorScheme();
        });
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkdir("Left files"));
        QVERIFY(root.mkdir("Right files"));
        userSettings().setValue("panes/left", root.filePath("Left files"));
        userSettings().setValue("panes/right", root.filePath("Right files"));
        userSettings().remove("window/size");
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *leftView = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(leftView);
        auto *left = qobject_cast<FilePanel *>(leftView->parentWidget());
        QVERIFY(left);
        const auto panels = window.findChildren<FilePanel *>();
        QCOMPARE(panels.size(), 2);
        auto *right = panels.first() == left ? panels.last() : panels.first();
        auto *rightView = right->findChild<QTreeView *>();
        QVERIFY(rightView);
        QTRY_COMPARE(left->directory(), root.filePath("Left files"));
        QTRY_COMPARE(right->directory(), root.filePath("Right files"));
        auto *leftRow = left->findChild<QWidget *>("panePathRow");
        auto *rightRow = right->findChild<QWidget *>("panePathRow");
        QVERIFY(leftRow && rightRow);
        QLabel *capacity = nullptr;
        QLabel *path = nullptr;
        for (auto *label : leftRow->findChildren<QLabel *>()) {
            if (label->accessibleName() == "Available and total space")
                capacity = label;
            else if (label->accessibleName() == "Left pane current path")
                path = label;
        }
        QVERIFY(capacity && path);
        QTRY_VERIFY(!capacity->text().isEmpty());
        QTRY_VERIFY(capacity->width() >= capacity->sizeHint().width());
        const auto otherLabels = rightRow->findChildren<QLabel *>();
        for (auto *label : otherLabels) {
            if (label->accessibleName() == "Available and total space") {
                QTRY_VERIFY(!label->text().isEmpty());
                QTRY_VERIFY(label->width() >= label->sizeHint().width());
            }
        }
        const QColor orange(197, 89, 11);
        const auto orangeRow = [orange](QWidget *row) {
            const QImage image = row->grab().toImage();
            const int border = qRound(qobject_cast<QFrame *>(row)->frameWidth() * image.devicePixelRatio());
            return image.pixelColor(border, border) == orange
                && image.pixelColor(image.width() / 2, border) == orange
                && image.pixelColor(image.width() - border - 1, image.height() - border - 1) == orange;
        };
        QTRY_VERIFY(orangeRow(leftRow));
        QVERIFY(!orangeRow(rightRow));
        QCOMPARE(capacity->palette().color(QPalette::WindowText), QColor(Qt::white));
        QCOMPARE(path->palette().color(QPalette::WindowText), QColor(Qt::white));
        auto *splitter = window.findChild<QSplitter *>();
        QVERIFY(splitter);
        QCOMPARE(splitter->handleWidth(), 3);
        QCOMPARE(leftRow->geometry().left(), 2);
        capture(&window, "active-left");
        QTest::keyClick(leftView, Qt::Key_Tab);
        QTRY_VERIFY(rightView->hasFocus());
        QTRY_VERIFY(orangeRow(rightRow));
        QVERIFY(!orangeRow(leftRow));
        window.resize(880, 540);
        capture(&window, "active-right-small");

        QTest::mouseClick(path, Qt::LeftButton);
        auto *edit = leftRow->findChild<QLineEdit *>();
        QVERIFY(edit);
        QTRY_VERIFY(edit->isVisible() && edit->hasFocus());
        QTRY_VERIFY(!orangeRow(leftRow));
        QTRY_VERIFY(capacity->grab().toImage().pixelColor(0, 0) == orange);
        QVERIFY(!orangeRow(rightRow));
        capture(&window, "active-path-edit-small");
        QTest::keyClick(edit, Qt::Key_Escape);
        QTRY_VERIFY(leftView->hasFocus());
        auto *handle = splitter->handle(1);
        const QList<int> before = splitter->sizes();
        const QPoint middle = handle->rect().center();
        QTest::mousePress(handle, Qt::LeftButton, Qt::NoModifier, middle);
        QTest::mouseMove(handle, middle + QPoint(40, 0));
        QTest::mouseRelease(handle, Qt::LeftButton, Qt::NoModifier, middle);
        QTRY_VERIFY(splitter->sizes() != before);
        capture(&window, "active-splitter-small");
        QTest::keyClick(leftView, Qt::Key_Q, Qt::ControlModifier);
        QTRY_VERIFY(!rightRow->isVisible());
        QTRY_VERIFY(orangeRow(leftRow));
        capture(&window, "active-quick-view-small");
        QTest::keyClick(leftView, Qt::Key_Q, Qt::ControlModifier);
        QTRY_VERIFY(rightRow->isVisible());
    }

    void scanFolderSizes()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkpath("A/nested"));
        QVERIFY(root.mkdir("B"));
        QVERIFY(root.mkdir("C"));
        for (const auto &path : {"A/nested/data", "C/data", "file.txt"}) {
            QFile file(root.filePath(path));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("hello"), 5);
        }
        userSettings().setValue("panes/left", root.path());
        userSettings().setValue("panes/right", root.path());
        QStringList completed;
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), root.path());
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 5);
        panel->focusCreatedFolder(root.path(), "A");
        QTRY_COMPARE(panel->currentItem().fileName(), "A");
        QTest::keyClick(view, Qt::Key_Insert);
        QTRY_COMPARE(panel->currentItem().fileName(), "B");
        connect(view->model(), &QAbstractItemModel::dataChanged, &window,
                [&](const QModelIndex &first, const QModelIndex &last) {
            if (first == last && first.column() == 2 && first.data().toString().trimmed() != "?")
                completed.append(first.siblingAtColumn(0).data(QFileSystemModel::FileNameRole).toString());
        });
        QTest::keyClick(view, Qt::Key_Period, Qt::ControlModifier);
        QTRY_COMPARE(completed, QStringList({"B", "C", "A"}));
        QCOMPARE(panel->currentItem().fileName(), "B");
        auto *label = panel->findChild<QLabel *>("paneTotals");
        QVERIFY(label);
        QTRY_COMPARE(label->text(), "Files 0/1    Folders 1/3    Bytes 5 / 15");
        capture(&window, "folder-scan");

        completed.clear();
        panel->focusCreatedFolder(root.path(), "file.txt");
        QTRY_COMPARE(panel->currentItem().fileName(), "file.txt");
        QAction *scan = nullptr;
        for (auto *action : window.findChildren<QAction *>())
            if (action->shortcut() == QKeySequence(Qt::ControlModifier | Qt::Key_Period))
                scan = action;
        QVERIFY(scan);
        scan->trigger();
        // Change the starting row before the first result reaches the event loop.
        view->selectionModel()->setCurrentIndex(view->model()->index(3, 0, view->rootIndex()),
                                                QItemSelectionModel::NoUpdate);
        scan->trigger();
        QTRY_COMPARE(completed, QStringList({"C", "A", "B"}));
        completed.clear();
        panel->focusCreatedFolder(root.path(), "file.txt");
        QTRY_COMPARE(panel->currentItem().fileName(), "file.txt");
        scan->trigger();
        QTRY_COMPARE(completed, QStringList({"A", "B", "C"}));
        QVERIFY(panel->openDirectory(root.filePath("B")));
        QTRY_COMPARE(panel->directory(), root.filePath("B"));
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 1);
        scan->trigger();
        QTRY_COMPARE(label->text(), "Files 0/0    Folders 0/0    Bytes 0 / 0");
    }

    void fileSortOrder()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString large = "large.txt";
        const QString recent = "recent.txt";
        for (const auto &name : {large, recent}) {
            QFile file(temp.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            const int bytes = name == large ? 10 : 1;
            QCOMPARE(file.write(QByteArray(bytes, 'x')), bytes);
            QVERIFY(file.flush());
            QVERIFY(file.setFileTime(QDateTime::currentDateTime().addDays(-bytes), QFileDevice::FileModificationTime));
        }
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", temp.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 3);
        auto *header = view->header();
        const auto firstFile = [&] {
            return view->model()->index(1, 0, view->rootIndex()).data(QFileSystemModel::FileNameRole).toString();
        };
        for (bool mouse : {false, true}) {
            for (auto column : {FilePanel::SortColumn::Modified, FilePanel::SortColumn::Size}) {
                const bool size = column == FilePanel::SortColumn::Size;
                const int section = static_cast<int>(column);
                const auto select = [&] {
                    if (mouse) {
                        const int x = header->sectionViewportPosition(section) + header->sectionSize(section) / 2;
                        QTest::mouseClick(header->viewport(), Qt::LeftButton, {}, QPoint(x, header->height() / 2));
                    } else {
                        QTest::keyClick(view, size ? Qt::Key_F6 : Qt::Key_F5, Qt::ControlModifier);
                    }
                };
                select();
                QTRY_COMPARE(header->sortIndicatorSection(), section);
                QCOMPARE(header->sortIndicatorOrder(), Qt::DescendingOrder);
                QTRY_COMPARE(firstFile(), size ? large : recent);
                if (mouse)
                    capture(&window, size ? "size-descending" : "date-descending");
                select();
                QCOMPARE(header->sortIndicatorOrder(), Qt::AscendingOrder);
                QTRY_COMPARE(firstFile(), size ? recent : large);
            }
        }
    }

    void liveColumnWidths()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", temp.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        const auto panes = window.findChildren<FilePanel *>();
        auto *automatic = panes.first()->findChild<QTreeView *>();
        auto *manual = panes.last()->findChild<QTreeView *>();
        QTRY_COMPARE(panes.first()->directory(), temp.path());
        QTRY_COMPARE(panes.last()->directory(), temp.path());
        QTRY_COMPARE(automatic->model()->rowCount(automatic->rootIndex()), 1);
        QTRY_COMPARE(manual->model()->rowCount(manual->rootIndex()), 1);
        const int initial = automatic->columnWidth(1);
        auto *header = manual->header();
        const QPoint edge(header->sectionViewportPosition(2) - 1, header->height() / 2);
        const int before = manual->columnWidth(1);
        QTest::mousePress(header->viewport(), Qt::LeftButton, {}, edge);
        QTest::mouseMove(header->viewport(), edge + QPoint(20, 0));
        QTest::mouseRelease(header->viewport(), Qt::LeftButton, {}, edge + QPoint(20, 0));
        const int adjusted = manual->columnWidth(1);
        QVERIFY(adjusted > before);

        QFile file(temp.filePath("file.longextension"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        QTRY_VERIFY(automatic->columnWidth(1) > initial);
        QTRY_COMPARE(manual->model()->rowCount(manual->rootIndex()), 2);
        QCOMPARE(manual->columnWidth(1), adjusted);
        capture(&window, "live-columns");
        QVERIFY(file.remove());
        QTRY_COMPARE(automatic->columnWidth(1), initial);
        QCOMPARE(manual->columnWidth(1), adjusted);
    }

#ifdef Q_OS_WIN
    void nativeIconsAfterNavigation()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QVERIFY(QDir(temp.path()).mkdir("child"));
        for (const auto *name : {"one.txt", "child/two.txt"}) {
            QFile file(temp.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", temp.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        auto *proxy = qobject_cast<QAbstractProxyModel *>(view->model());
        QVERIFY(panel && proxy);
        QTRY_COMPARE(panel->directory(), temp.path());
        for (bool child : {true, false}) {
            const auto name = child ? "two.txt" : "one.txt";
            QVERIFY(panel->openDirectory(child ? temp.filePath("child") : temp.path(), name));
            QTRY_COMPARE(panel->currentItem().fileName(), name);
            const QPersistentModelIndex row = view->currentIndex();
            const auto fallback = proxy->mapToSource(row).data(Qt::DecorationRole).value<QIcon>();
            QVERIFY(!fallback.isNull());
            QTRY_VERIFY(row.data(Qt::DecorationRole).value<QIcon>().cacheKey() != fallback.cacheKey());
            QVERIFY(!row.data(Qt::DecorationRole).value<QIcon>().isNull());
            capture(&window, child ? "icons-child" : "icons-return");
        }
    }
#endif

    void activeFolderTitle()
    {
        QCOMPARE(shortFolderPath("D:/"), "D:/");
        QCOMPARE(shortFolderPath("D:/Projects"), "D:/Projects");
        QCOMPARE(shortFolderPath("D:/Projects/2026"), "D:/Projects/2026");
        QCOMPARE(shortFolderPath("D:/Projects/2026/VovaCommander"), "2026/VovaCommander");
        QCOMPARE(shortFolderPath("/"), "/");
        QCOMPARE(shortFolderPath("/home"), "/home");
        QCOMPARE(shortFolderPath("/home/gogan"), "/home/gogan");
        QCOMPARE(shortFolderPath("/home/gogan/SB"), "gogan/SB");
        QCOMPARE(shortFolderPath("//"), "Network");
        QCOMPARE(shortFolderPath("//host/share/"), "//host/share");
        QCOMPARE(shortFolderPath("//host/share/data"), "//host/share/data");
        QCOMPARE(shortFolderPath("//host/share/a/b/c"), "b/c");
        QCOMPARE(shortFolderPath("/home/alex/data.zip/docs/"), "data.zip/docs");

        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QVERIFY(QDir(temp.path()).mkpath("Projects/2026/VovaCommander"));
        userSettings().setValue("panes/left", temp.filePath("Projects/2026/VovaCommander"));
        userSettings().setValue("panes/right", temp.filePath("Projects/2026"));
        userSettings().remove("window/size");
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        const auto suffix = QStringLiteral(" - VC " VOVACOMMANDER_VERSION);
        QTRY_COMPARE(window.windowTitle(), QDir::toNativeSeparators("2026/VovaCommander") + suffix);
        capture(&window, "active-folder-title");
        QTest::keyClick(window.windowHandle(), Qt::Key_Tab);
        QTRY_COMPARE(window.windowTitle(), QDir::toNativeSeparators("Projects/2026") + suffix);
        QTest::keyClick(window.windowHandle(), Qt::Key_Backspace);
        QTRY_COMPARE(window.windowTitle(), QDir(temp.path()).dirName() + QDir::separator() + "Projects" + suffix);
    }

    void sizeColumnAfterNavigation()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QVERIFY(QDir(temp.path()).mkdir("empty"));
        for (int i = 0; i < 80; ++i) {
            QFile file(temp.filePath(QString::number(i) + ".dat"));
            QVERIFY(file.open(QIODevice::WriteOnly));
            if (i == 0)
                QVERIFY(file.resize(123456789));
        }
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", temp.filePath("empty"));
        userSettings().remove("window/size");
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_VERIFY(view->verticalScrollBar()->isVisible());
        capture(&window, "sizes-initial");
        QVERIFY(panel->openDirectory(temp.filePath("empty")));
        QTRY_VERIFY(!view->verticalScrollBar()->isVisible());
        QVERIFY(panel->openDirectory(temp.path(), "0.dat"));
        QTRY_COMPARE(panel->currentItem().fileName(), "0.dat");
        QTRY_VERIFY(view->verticalScrollBar()->isVisible());
        const QPersistentModelIndex size = view->currentIndex().siblingAtColumn(2);
        QCOMPARE(size.data().toString(), "123 456 789");
        QTRY_VERIFY(view->columnWidth(2) >= view->sizeHintForIndex(size).width());
        capture(&window, "sizes-return");
        window.resize(1350, 720);
        capture(&window, "sizes-wide");
    }

    void prefixSearchPosition()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QVERIFY(QDir(temp.path()).mkdir("Documents"));
        QVERIFY(QDir(temp.path()).mkdir("Music"));
        QVERIFY(QFile(temp.filePath("dog.txt")).open(QIODevice::WriteOnly));
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", temp.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 4);
        auto *totals = panel->findChild<QLabel *>("paneTotals");
        QVERIFY(totals);
        const int top = view->y();
        QTest::keyClick(view, Qt::Key_D, Qt::AltModifier);
        auto *edit = qobject_cast<QLineEdit *>(QApplication::focusWidget());
        QVERIFY(edit);
        QCOMPARE(edit->parentWidget(), panel);
        QTRY_VERIFY(edit->y() > view->geometry().bottom());
        QVERIFY(edit->geometry().bottom() < totals->y());
        QCOMPARE(view->y(), top);
        QCOMPARE(panel->currentItem().fileName(), QString("Documents"));
        capture(&window, "prefix-match");
#ifdef Q_OS_LINUX
        const auto row = view->visualRect(view->currentIndex());
        const auto image = view->viewport()->grab().toImage();
        const auto pixel = image.pixelColor(QPoint(row.right() - 8, row.center().y()) * image.devicePixelRatio());
        QVERIFY(pixel != view->palette().color(QPalette::Base));
        QVERIFY(pixel != view->palette().color(QPalette::Highlight));
        QVERIFY(pixel != iconOrange);
#endif
        QTest::keyClick(edit, Qt::Key_X);
        QTest::keyClick(edit, Qt::Key_Z, Qt::AltModifier);
        QCOMPARE(edit->text(), "d");
        QTest::keyClick(edit, Qt::Key_O);
        QCOMPARE(edit->text(), "do");
        QTest::keyClick(edit, Qt::Key_Insert);
        QCOMPARE(panel->currentItem().fileName(), "dog.txt");
        QCOMPARE(panel->markedItems().size(), 1);
        QTest::keyClick(edit, Qt::Key_Up, Qt::ShiftModifier);
        QCOMPARE(panel->currentItem().fileName(), "Documents");
        QCOMPARE(panel->markedItems().size(), 2);
        QTest::keyClick(edit, Qt::Key_Down, Qt::ShiftModifier);
        QCOMPARE(panel->currentItem().fileName(), "dog.txt");
        QCOMPARE(panel->markedItems().size(), 1);
        QCOMPARE(panel->markedItems().first().fileName(), "dog.txt");
        QCOMPARE(edit->text(), "do");
        QVERIFY(edit->hasFocus());
        capture(&window, "prefix-search");
        window.resize(880, 540);
        QTRY_VERIFY(edit->y() > view->geometry().bottom());
        QVERIFY(edit->geometry().bottom() < totals->y());
        capture(&window, "prefix-search-small");
        const int resizedTop = view->y();
        QTest::keyClick(edit, Qt::Key_Escape);
        QVERIFY(edit->isHidden());
        QTRY_VERIFY(view->hasFocus());
        QCOMPARE(view->y(), resizedTop);
        QVERIFY(edit->text().isEmpty());
        QTest::keyClick(view, Qt::Key_D, Qt::AltModifier);
        QTRY_VERIFY(edit->hasFocus());
        QTest::mouseClick(totals, Qt::LeftButton);
        QTRY_VERIFY(edit->isHidden());
        QVERIFY(edit->text().isEmpty());
        QCOMPARE(panel->markedItems().size(), 1);

        view->setFocus();
        QTest::keyClick(view, Qt::Key_D, Qt::AltModifier);
        QTRY_VERIFY(edit->hasFocus());
        auto panes = window.findChildren<FilePanel *>();
        panes.removeOne(panel);
        auto *other = panes.first()->findChild<QTreeView *>();
        QTest::mouseClick(other->viewport(), Qt::LeftButton);
        QTRY_VERIFY(edit->isHidden());
        QTRY_VERIFY(other->hasFocus());
        QCOMPARE(panel->currentItem().fileName(), "Documents");
    }

    void creationNames()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QVERIFY(QDir(temp.path()).mkdir("Documents"));
        QFile file(temp.filePath("report.final.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", temp.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 3);
        for (int row = -1; row < 3; ++row) {
            const auto index = view->model()->index(row, 0, view->rootIndex());
            view->setCurrentIndex(index);
            const QString expected = row <= 0 ? QString() : index.data(QFileSystemModel::FileNameRole).toString();
            for (auto key : {Qt::Key_F7, Qt::Key_F4}) {
                window.activateWindow();
                view->setFocus();
                QTRY_VERIFY(window.isActiveWindow() && view->hasFocus());
                bool checked = false;
                QTimer timer;
                connect(&timer, &QTimer::timeout, &window, [&] {
                    auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                    if (!dialog)
                        return;
                    timer.stop();
                    const auto close = qScopeGuard([dialog] { dialog->reject(); });
                    auto *prompt = qobject_cast<QInputDialog *>(dialog);
                    QVERIFY(prompt);
                    auto *edit = prompt->findChild<QLineEdit *>();
                    QVERIFY(edit);
                    QCOMPARE(edit->text(), expected);
                    QCOMPARE(edit->selectedText(), expected);
                    if (row == 2)
                        capture(prompt, key == Qt::Key_F7 ? "new-folder" : "create-file");
                    QTest::keyClicks(edit, "new");
                    QCOMPARE(edit->text(), QString("new"));
                    checked = true;
                });
                // The runner's key-event delay can process timers before the shortcut opens the dialog.
                timer.start(15);
                QTest::keyClick(window.windowHandle(), key, key == Qt::Key_F4 ? Qt::ShiftModifier : Qt::NoModifier);
                QTRY_VERIFY(checked);
            }
        }
    }

#ifdef Q_OS_LINUX
    void removableVolumes()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto card = temp.filePath("Boot");
        const auto data = temp.filePath("Data");
        QVERIFY(QDir().mkdir(card));
        QVERIFY(QDir().mkdir(data));
        const auto script = [&](QString name, QByteArray content) {
            QFile file(temp.filePath(name));
            return file.open(QIODevice::WriteOnly) && file.write("#!/bin/sh\n" + content) > 0
                && file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        };
        QVERIFY(script("lsblk", QString(R"json(
cd "$(dirname "$0")"
if test -f removed; then echo '{"blockdevices":[]}'; exit; fi
mount='"%1"'
if test -f unmounted; then mount=null; fi
cat <<END
{"blockdevices":[
{"name":"/dev/root","mountpoint":"/"},
{"name":"/dev/loop1","type":"loop","mountpoint":"/snap/app/42"},
{"name":"/dev/fixed1","type":"part","label":"sys","fstype":"ntfs"},
{"name":"/dev/fixed2","type":"part","fstype":"ntfs","parttype":"de94bba4-06d1-4d40-a16a-bfd50179d6ac"},
{"name":"/dev/fixed3","type":"part","label":"ssd","fstype":"ntfs"},
{"name":"/dev/fixed4","type":"part","label":"hdd","fstype":"ntfs"},
{"name":"/dev/testcard","rm":true},
{"name":"/dev/testcard1","pkname":"/dev/testcard","label":"Boot","fstype":"vfat","mountpoint":$mount},
{"name":"/dev/testcard2","pkname":"/dev/testcard","label":"Data","fstype":"ext4","mountpoint":"%2"}]}
END
)json").arg(card, data).toUtf8()));
        QVERIFY(script("udisksctl", R"sh(
cd "$(dirname "$0")"
if test "$*" = "unmount --block-device /dev/testcard1"; then touch unmounted; exit; fi
if test "$*" = "mount --block-device /dev/testcard1"; then unlink unmounted; exit; fi
echo "Device busy" >&2
exit 1
)sh"));
        const auto path = qgetenv("PATH");
        const auto restore = qScopeGuard([&] { qputenv("PATH", path); });
        qputenv("PATH", temp.path().toUtf8() + ':' + path);
        // Keep shares mounted on the development machine out of the drive list.
        const auto runtime = qgetenv("XDG_RUNTIME_DIR");
        const auto restoreRuntime = qScopeGuard([&] { qputenv("XDG_RUNTIME_DIR", runtime); });
        qputenv("XDG_RUNTIME_DIR", temp.path().toUtf8());
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", temp.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        const auto panes = window.findChildren<FilePanel *>();
        QCOMPARE(panes.size(), 2);
        auto *bar = panes.first()->findChild<DriveBar *>();
        const auto button = [bar](QString name) -> QToolButton * {
            for (auto *b : bar->findChildren<QToolButton *>())
                if (b->isVisible() && b->text() == name)
                    return b;
            return nullptr;
        };
        QTRY_VERIFY(button("Boot") && button("Data"));
        QTRY_COMPARE(bar->findChildren<QToolButton *>().size(), 7);
        QVERIFY(button("sys") && button("ssd") && button("hdd"));
        QTRY_VERIFY(button("sys")->x() < button("ssd")->x() && button("ssd")->x() < button("hdd")->x());
        QVERIFY(button("~"));
        button("~")->click();
        QTRY_COMPARE(panes.first()->directory(), QDir::homePath());
        QCOMPARE(panes.last()->directory(), temp.path());
        const auto orangeDrive = [](QToolButton *drive) {
            const auto image = drive->grab().toImage();
            return image.pixelColor(qRound(3 * image.devicePixelRatio()), image.height() / 2)
                == QColor(197, 89, 11);
        };
        QCOMPARE(button("/")->contextMenuPolicy(), Qt::DefaultContextMenu);
        QVERIFY(orangeDrive(button("/")));
        button("Data")->click();
        QTRY_COMPARE(panes.first()->directory(), data);
        QCOMPARE(panes.last()->directory(), temp.path());
        QVERIFY(button("Data")->isChecked());
        QVERIFY(!button("/")->isChecked());
        QVERIFY(orangeDrive(button("Data")));
        QVERIFY(!orangeDrive(button("/")));
        QCOMPARE(DriveBar::mountForPath(data + "2/path"), QString("/"));
        capture(&window, "volumes");
        const auto unmount = [&](QToolButton *drive) {
            QTimer::singleShot(80, bar, [&] {
                auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                if (!menu)
                    return;
                capture(menu, "unmount");
                QTest::keyClick(menu, Qt::Key_Down);
                QTest::keyClick(menu, Qt::Key_Return);
            });
            drive->customContextMenuRequested(QPoint(0, 0));
        };
        unmount(button("Boot"));
        QTRY_VERIFY(button("Boot") && button("Boot")->property("mount").toString().isEmpty());
        QVERIFY(button("Data")->isEnabled());
        QVERIFY(!orangeDrive(button("Boot")));
        QVERIFY(orangeDrive(button("Data")));
        window.resize(880, 540);
        capture(&window, "volumes-small");
        for (auto *pane : panes) {
            auto *list = pane->findChild<DriveBar *>();
            bool enabled = false;
            QTimer::singleShot(80, list, [&] {
                auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                if (!menu)
                    return;
                for (auto *action : menu->actions())
                    if (action->text() == "Boot")
                        enabled = action->isEnabled();
                menu->close();
            });
            list->showMenu();
            QVERIFY(enabled);
        }
        button("Boot")->click();
        QTRY_COMPARE(panes.first()->directory(), card);
        QCOMPARE(panes.last()->directory(), temp.path());
        bool busy = false;
        QTimer close;
        connect(&close, &QTimer::timeout, &window, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                busy = box->text().contains("busy");
                box->accept();
            }
        });
        close.start(20);
        button("sys")->click();
        QTRY_VERIFY(busy);
        QCOMPARE(panes.first()->directory(), card);
        busy = false;
        unmount(button("Data"));
        QTRY_VERIFY(busy);
        QVERIFY(button("Data")->isEnabled());
        QVERIFY(QFile(temp.filePath("removed")).open(QIODevice::WriteOnly));
        QTRY_COMPARE(bar->findChildren<QToolButton *>().size(), 2);
    }
#endif

    void commandCompletion()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        for (const auto name : {"Apps", "Apple tools", "Other", "App.exe"})
            QVERIFY(root.mkdir(name));
        for (const auto name : {"AppOne.exe", "AppTwo.CMD", "AppNotes.txt", "report data.txt", "Apps/nested.txt"}) {
            QFile file(root.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.close();
#ifdef Q_OS_LINUX
            if (!file.fileName().endsWith(".txt"))
                QVERIFY(file.setPermissions(file.permissions() | QFile::ExeOwner));
#endif
        }
        CommandLine line;
        line.resize(640, line.sizeHint().height());
        line.setDirectory(temp.path());
        line.show();
        auto *input = line.findChild<QLineEdit *>();
        input->setFocus();
        QVERIFY(QTest::qWaitForWindowActive(&line));
        auto *popup = line.findChild<QCompleter *>()->popup();
        QSignalSpy runs(&line, &CommandLine::runRequested);
        const auto tab = [&](const QString &text) {
            input->setText(text);
            QTest::keyClick(input, Qt::Key_Tab);
        };
        const auto acceptSingle = [&](const QString &text) {
            QTRY_VERIFY(popup->isVisible());
            QCOMPARE(popup->model()->rowCount(), 1);
            QCOMPARE(input->text(), text);
            QTest::keyClick(popup, Qt::Key_Tab);
            QTRY_VERIFY(input->hasFocus());
        };
#ifdef Q_OS_WIN
        tab("appo");
        acceptSingle("appo");
        QCOMPARE(input->text(), "AppOne.exe");
#else
        tab("appo");
        QCOMPARE(input->text(), "appo");
        tab("AppO");
        acceptSingle("AppO");
        QCOMPARE(input->text(), "./AppOne.exe");
#endif
        tab("App");
        QTRY_VERIFY(popup->isVisible());
        QCOMPARE(popup->model()->rowCount(), 2);
        QCOMPARE(popup->currentIndex().row(), 0);
        QVERIFY(popup->selectionModel()->isSelected(popup->currentIndex()));
        capture(popup, "tab-programs");
        QTest::mouseClick(popup->viewport(), Qt::LeftButton, Qt::NoModifier,
                          popup->visualRect(popup->currentIndex()).center());
        QCOMPARE(input->text(), "App");
        tab("App");
        QTRY_VERIFY(popup->isVisible());
        QTest::keyClick(popup, Qt::Key_Down);
        QCOMPARE(popup->currentIndex().row(), 1);
        QTest::keyClick(popup, Qt::Key_Tab);
        QVERIFY(input->text().endsWith("AppTwo.CMD"));
        QVERIFY(input->hasFocus());
        QVERIFY(runs.isEmpty());
        tab("tool App");
        QTRY_VERIFY(popup->isVisible());
        QCOMPARE(popup->model()->rowCount(), 6);
        capture(popup, "tab-arguments");
        QTest::keyClick(popup, Qt::Key_Tab);
        tab("\"my program\"  --file rep");
        acceptSingle("\"my program\"  --file rep");
        QCOMPARE(input->text(), "\"my program\"  --file \"report data.txt\"");
        input->setText("tool rep --flag");
        input->setCursorPosition(8);
        QTest::keyClick(input, Qt::Key_Tab);
        acceptSingle("tool rep --flag");
        QCOMPARE(input->text(), "tool \"report data.txt\" --flag");
        QCOMPARE(input->cursorPosition(), 22);
        tab("tool Apps/nes");
        acceptSingle("tool Apps/nes");
        QCOMPARE(input->text(), QDir::toNativeSeparators("tool Apps/nested.txt"));
        tab("tool absent");
        QCOMPARE(input->text(), "tool absent");
        QVERIFY(input->hasFocus());
        input->clear();
        QTest::keyClicks(input, "cd ");
        QVERIFY(!popup->isVisible());
        QTest::keyClick(input, Qt::Key_Tab);
        QTRY_VERIFY(popup->isVisible());
        QCOMPARE(popup->model()->rowCount(), 4);
        QCOMPARE(popup->currentIndex().row(), 0);
        QTest::keyClicks(popup, "Ap");
        QTRY_VERIFY(popup->isVisible());
        QCOMPARE(popup->model()->rowCount(), 3);
        QCOMPARE(popup->currentIndex().row(), 0);
        QTest::keyClick(popup, Qt::Key_Tab);
        tab("cd App");
        QTest::keyClicks(popup, "l");
        acceptSingle("cd Appl");
        QCOMPARE(input->text(), "cd \"Apple tools\"");
        tab("cd App");
        QTRY_VERIFY(popup->isVisible());
        QCOMPARE(popup->model()->rowCount(), 3);
        QCOMPARE(popup->currentIndex().row(), 0);
        capture(popup, "tab-directories");
        const auto command = popup->currentIndex().data().toString();
        QTest::keyClick(popup, Qt::Key_Return);
        QCOMPARE(runs.size(), 1);
        QCOMPARE(runs.first().first().toString(), command);
    }

    void historySelection()
    {
        CommandLine line;
        line.resize(660, line.sizeHint().height());
        line.show();
        auto *input = line.findChild<QLineEdit *>();
        input->setFocus();
        QVERIFY(QTest::qWaitForWindowActive(&line));
        QSignalSpy runs(&line, &CommandLine::runRequested);
        for (const QString &text : {"history-test first", "history-test second"}) {
            input->setText(text);
            QTest::keyClick(input, Qt::Key_Return);
        }
        input->setText("history-test");
        QTest::keyClick(input, Qt::Key_Down, Qt::ControlModifier);
        auto *popup = line.findChild<QCompleter *>()->popup();
        QTRY_VERIFY(popup->isVisible());
        QCOMPARE(popup->currentIndex().row(), 0);
        QVERIFY(popup->selectionModel()->isSelected(popup->currentIndex()));
        QCOMPARE(popup->currentIndex().data().toString(), QString("history-test second"));
        QCOMPARE(input->text(), QString("history-test"));
        capture(popup, "history");
        QTest::keyClick(popup, Qt::Key_Tab);
        QCOMPARE(input->text(), QString("history-test second"));
        QCOMPARE(runs.size(), 2);
    }

    void commandPopupFocus()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkdir("Alpha"));
        QVERIFY(root.mkdir("Alpine"));
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", temp.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 3);
        auto *line = window.findChild<CommandLine *>();
        auto *input = line->findChild<QLineEdit *>();
        auto *popup = line->findChild<QCompleter *>()->popup();
        // Seed history without executing a shell command or changing directories.
        disconnect(line, &CommandLine::runRequested, &window, nullptr);
        for (const auto &text : {"cd Alpha", "cd Alpine"}) {
            line->typeText(text);
            QTest::keyClick(input, Qt::Key_Return);
            input->clear();
        }
        QSignalSpy runs(line, &CommandLine::runRequested);
        QSignalSpy returns(line, &CommandLine::returnToPanelRequested);
        QTest::keyClicks(input, "abc");
        for (int i = 0; i < 3; ++i)
            QTest::keyClick(input, Qt::Key_Backspace);
        QVERIFY(input->text().isEmpty());
        QTest::keyClick(input, Qt::Key_Down, Qt::ControlModifier);
        QTRY_VERIFY(popup->isVisible());
        QTest::keyClick(popup, Qt::Key_Down);
        QCOMPARE(popup->currentIndex().row(), 1);
        QVERIFY(returns.isEmpty());
        capture(popup, "empty-history");
        QTest::keyClick(popup->windowHandle(), Qt::Key_Escape);
        QTRY_VERIFY(!popup->isVisible());
        QTRY_VERIFY(input->hasFocus());
        QVERIFY(returns.isEmpty());
        QVERIFY(input->text().isEmpty());
        capture(&window, "history-dismissed");
        QTest::keyClick(window.windowHandle(), Qt::Key_Escape);
        QTRY_VERIFY(view->hasFocus());
        QCOMPARE(returns.size(), 1);
        const auto cursor = view->currentIndex();
        for (auto key : {Qt::Key_Up, Qt::Key_Down}) {
            input->setFocus();
            QTRY_VERIFY(input->hasFocus());
            QTest::keyClick(input, key);
            QTRY_VERIFY(view->hasFocus());
            QCOMPARE(view->currentIndex(), cursor);
        }
        QCOMPARE(returns.size(), 3);
        line->typeText("cd Al");
        QTest::keyClick(input, Qt::Key_Tab);
        QTRY_VERIFY(popup->isVisible());
        QTest::keyClick(popup->windowHandle(), Qt::Key_Escape);
        QTRY_VERIFY(!popup->isVisible());
        QTRY_VERIFY(input->hasFocus());
        QCOMPARE(input->text(), "cd Al");
        window.resize(880, 540);
        capture(&window, "completion-dismissed-small");
        QTest::keyClick(input, Qt::Key_Down);
        QVERIFY(input->hasFocus());
        QCOMPARE(returns.size(), 3);
        QVERIFY(runs.isEmpty());
    }

    void insertCommandName()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QVERIFY(QDir(temp.path()).mkdir("Documents"));
        QFile file(temp.filePath("my report.final.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", temp.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *line = window.findChild<CommandLine *>();
        QVERIFY(line);
        auto *input = line->findChild<QLineEdit *>();
        QVERIFY(input);
        QSignalSpy runs(line, &CommandLine::runRequested);
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 3);
        QTest::keyClick(view, Qt::Key_Return, Qt::ControlModifier);
        QVERIFY(input->text().isEmpty());
        QVERIFY(view->hasFocus());
        QTest::keyClick(view, Qt::Key_Down);
        QTest::keyClick(view, Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(input->text(), "Documents");
        QVERIFY(input->hasFocus());
        QTest::keyClick(input, Qt::Key_Escape);
        QTest::keyClick(view, Qt::Key_Insert);
        input->setText("echo  end");
        input->setCursorPosition(5);
        QTest::keyClick(view, Qt::Key_Enter, Qt::ControlModifier | Qt::KeypadModifier);
        QCOMPARE(input->text(), "echo \"my report.final.txt\" end");
        capture(&window, "command-name");
        input->selectAll();
        QTest::keyClick(input, Qt::Key_Return, Qt::ControlModifier);
        QCOMPARE(input->text(), "\"my report.final.txt\"");
        input->clear();
        QTest::keyClick(input, Qt::Key_Enter, Qt::ControlModifier | Qt::KeypadModifier);
        QCOMPARE(input->text(), "\"my report.final.txt\"");
        QVERIFY(runs.isEmpty());
    }

    void commandDirectory()
    {
        QTemporaryDir temp(QDir::tempPath() + "/command folder-XXXXXX");
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkdir("target"));
        userSettings().setValue("panes/left", root.path());
        userSettings().setValue("panes/right", root.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        auto *line = window.findChild<CommandLine *>();
        QVERIFY(line);
        auto *input = line->findChild<QLineEdit *>();
        QVERIFY(input);
        QTRY_COMPARE(panel->directory(), root.path());
        const auto panels = window.findChildren<FilePanel *>();
        QCOMPARE(panels.size(), 2);
        auto *opposite = panels.first() == panel ? panels.last() : panels.first();
        QCOMPARE(line->directoryCommandPath("cd target"), QString("target"));
        QCOMPARE(line->directoryCommandPath("cd /d \"target\""), QString("target"));
        QVERIFY(line->directoryCommandPath("cdrom.exe").isEmpty());
        QVERIFY(line->directoryCommandPath("cd target & dir").isEmpty());
        QString prefix = "cd ";
#ifdef Q_OS_WIN
        QCOMPARE(line->directoryCommandPath(R"(cd\\\uranus.fp.local\fp_internal_soft_binaries\Jenkins-Builds)"),
                 QString("//uranus.fp.local/fp_internal_soft_binaries/Jenkins-Builds"));
        QCOMPARE(line->directoryCommandPath(R"(cd\\server\share)"), QString("//server/share"));
        QCOMPARE(line->directoryCommandPath(R"(cd\folder)"), root.path().left(2) + "/folder");
        QCOMPARE(line->directoryCommandPath("cd.."), QString(".."));
        prefix = "cd";
#endif
        input->setFocus();
        input->setText("cd tar");
        QTest::keyClick(input, Qt::Key_Tab);
        auto *popup = line->findChild<QCompleter *>()->popup();
        QTRY_VERIFY(popup->isVisible());
        QCOMPARE(input->text(), "cd tar");
        QTest::keyClick(popup, Qt::Key_Tab);
        QCOMPARE(input->text(), "cd target");
        QVERIFY(input->hasFocus());
        input->clear();
        const QString typed = prefix + QDir::toNativeSeparators(root.filePath("targ"));
        const QString target = QDir::toNativeSeparators(root.filePath("target"));
        const QString completed = prefix + (target.contains(u' ') ? u'"' + target + u'"' : target);
        line->typeText(typed);
        QCOMPARE(input->text(), typed);
        QVERIFY(!popup->isVisible());
        QTest::keyClick(input, Qt::Key_Backspace);
        QCOMPARE(input->text(), typed.chopped(1));
        QVERIFY(!popup->isVisible());
        QTest::keyClick(input, Qt::Key_Tab);
        QTRY_VERIFY(popup->isVisible());
        QCOMPARE(input->text(), typed.chopped(1));
        QCOMPARE(popup->currentIndex().data().toString(), completed);
        capture(popup, "cd-single");
        QTest::keyClick(popup, Qt::Key_Tab);
        QTRY_COMPARE(input->text(), completed);
        capture(&window, "cd-completion");
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_COMPARE(panel->directory(), root.filePath("target"));
        QCOMPARE(opposite->directory(), root.path());
        QVERIFY(input->text().isEmpty());
#ifdef Q_OS_LINUX
        openedUrl_.clear();
        QDesktopServices::setUrlHandler("file", this, "recordOpen");
        const auto resetHandler = qScopeGuard([] { QDesktopServices::unsetUrlHandler("file"); });
        line->typeText(".");
        capture(&window, "dot-command");
        QTest::keyClick(input, Qt::Key_Return);
        QCOMPARE(openedUrl_.toLocalFile(), root.filePath("target"));
        QCOMPARE(panel->directory(), root.filePath("target"));
        QCOMPARE(opposite->directory(), root.path());
        QVERIFY(input->text().isEmpty());
#endif
        const QString back = QStringLiteral("cd") +
#ifdef Q_OS_WIN
            QStringLiteral("..");
#else
            QStringLiteral(" ..");
#endif
        input->setText(back);
        input->setFocus();
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_COMPARE(panel->directory(), root.path());
#ifdef Q_OS_WIN
        // The local smoke test can use the Windows administrative share when available.
        if (qEnvironmentVariableIsSet("COMMANDER_TEST_LOCAL_UNC")) {
            const QString unc = "//localhost/" + root.path().left(1) + '$' + root.path().mid(2);
            QVERIFY(QFileInfo(unc).isDir());
            input->setText("cd\\" + QDir::toNativeSeparators(unc));
            input->setFocus();
            QTest::keyClick(input, Qt::Key_Return);
            QTRY_COMPARE(panel->directory(), unc);
            QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 2);
            QTRY_COMPARE(panel->findChild<QLabel *>("paneTotals")->text(), "Files 0/0    Folders 0/1    Bytes 0 / 0");
            QCOMPARE(opposite->directory(), root.path());
            QCOMPARE(line->directoryCommandPath(R"(cd\folder)"), unc.section(u'/', 0, 3) + "/folder");
            capture(&window, "cd-unc");
        }
#endif
    }

#ifdef Q_OS_WIN
    void loopbackShares()
    {
        const QString pc = "//127.0.0.1";
        QString error;
        const auto shares = networkChildren(pc, [] { return false; }, error);
        if (shares.isEmpty())
            QSKIP("No visible disk shares on the loopback server.");
        QString share;
        for (const auto &name : shares) {
            if (QFileInfo(pc + '/' + name).isDir()) {
                share = name;
                if (name.compare("shared", Qt::CaseInsensitive) == 0)
                    break;
            }
        }
        if (share.isEmpty())
            QSKIP("No accessible loopback shares.");
        const QString path = pc + '/' + share;
        QTemporaryDir other;
        QVERIFY(other.isValid());
        userSettings().setValue("panes/left", path);
        userSettings().setValue("panes/right", other.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        auto panes = window.findChildren<FilePanel *>();
        panes.removeOne(panel);
        QCOMPARE(panes.size(), 1);
        QTRY_COMPARE(panel->directory(), path);
        QTRY_COMPARE(panes.first()->directory(), other.path());
        QLabel *space = nullptr;
        for (auto *label : panel->findChildren<QLabel *>())
            if (label->accessibleName() == "Available and total space")
                space = label;
        QVERIFY(space);
        QTRY_VERIFY(space->text().contains(" free / "));
        const auto cursor = [&] { return view->currentIndex().data(QFileSystemModel::FileNameRole).toString(); };
        QCOMPARE(cursor(), "..");
        QCOMPARE(panel->directoryAtCursor(), path);
        QTRY_VERIFY(space->width() >= space->sizeHint().width());
        capture(&window, "share-root");
        window.resize(880, 540);
        QTRY_VERIFY(space->width() >= space->sizeHint().width());
        capture(&window, "share-root-small");
        QTest::keyClick(view, Qt::Key_Return);
        QTRY_COMPARE(panel->directory(), pc);
        QCOMPARE(cursor(), share);
        QVERIFY(panel->selectedItems().isEmpty());
        QVERIFY(space->text().isEmpty());
        QCOMPARE(view->model()->rowCount(view->rootIndex()), shares.size() + 1);
        QTRY_VERIFY(panel->findChild<QLabel *>("paneTotals")->text().contains(QString("Folders 0/%1").arg(shares.size())));
        capture(&window, "pc-shares");
        QTest::keyClick(view, Qt::Key_Backspace);
        QTRY_COMPARE(panel->directory(), "//");
        QCOMPARE(cursor(), "127.0.0.1");
        QCOMPARE(panel->directoryAtCursor(), pc);
        QTRY_VERIFY(panel->findChild<QLabel *>("paneTotals")->text().contains(
            QString("Folders 0/%1").arg(view->model()->rowCount(view->rootIndex()))));
        capture(&window, "network-pcs");
        QTest::keyClick(view, Qt::Key_Return);
        QTRY_COMPARE(panel->directory(), pc);
        QCOMPARE(cursor(), "..");
        QTest::keyClick(view, Qt::Key_Down);
        QTRY_VERIFY(cursor() != "..");
        for (int i = 0; i < shares.size() && cursor() != share; ++i)
            QTest::keyClick(view, Qt::Key_Down);
        QCOMPARE(cursor(), share);
        QTest::keyClick(view, Qt::Key_Return);
        QTRY_COMPARE(panel->directory(), path);
        QTRY_VERIFY(space->text().contains(" free / "));
        QCOMPARE(panes.first()->directory(), other.path());
        for (const auto &name : shares) {
            const auto second = pc + '/' + name;
            if (name == share || !QFileInfo(second).isDir())
                continue;
            QVERIFY(panes.first()->openDirectory(second));
            QTRY_COMPARE(panes.first()->directory(), second);
            bool checked = false;
            for (auto *label : panes.first()->findChildren<QLabel *>()) {
                if (label->accessibleName() == "Available and total space") {
                    QTRY_VERIFY(label->text().contains(" free / "));
                    checked = true;
                }
            }
            QVERIFY(checked);
            QCOMPARE(panel->directory(), path);
            QVERIFY(space->text().contains(" free / "));
            break;
        }
    }

    void loopbackFileOperations()
    {
        QString error;
        const auto names = networkChildren("//127.0.0.1", [] { return false; }, error);
        if (!names.contains("shared", Qt::CaseInsensitive))
            QSKIP("No loopback share named shared.");
        QTemporaryDir temp("//127.0.0.1/shared/VovaCommander-XXXXXX");
        if (!temp.isValid())
            QSKIP("Cannot create a disposable folder in the loopback share.");
        QDir root(temp.path());
        QVERIFY(root.mkdir("out"));
        QFile file(root.filePath("sample.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::NewOnly));
        QCOMPARE(file.write("contents"), 8);
        file.close();
        QVERIFY(root.rename("sample.txt", "renamed.txt"));
        QWidget owner;
        FileOperations::TransferProgress progress;
        FileConflicts conflicts(&owner, "Loopback");
        const auto cancel = [] { return false; };
        QTimer timer;
        QStringList answers{"Abort"};
        answerOperation(timer, answers);
        for (bool move : {false, true}) {
            const auto name = move ? "moved.txt" : "copied.txt";
            auto job = QtConcurrent::run([&] {
                return FileOperations::runTransfer({QFileInfo(root.filePath("renamed.txt"))}, root.path(),
                    root.filePath("out"), name, move ? TransferMode::Move : TransferMode::Copy, progress, conflicts, cancel);
            });
            QTRY_VERIFY(job.isFinished());
            QVERIFY(job.result().validDestination);
            QVERIFY2(job.result().failures.isEmpty(), qPrintable(job.result().failures.join('\n')));
            QCOMPARE(root.exists("renamed.txt"), !move);
            QFile output(root.filePath(QString("out/") + name));
            QVERIFY(output.open(QIODevice::ReadOnly));
            QCOMPARE(output.readAll(), "contents");
        }
        auto removal = QtConcurrent::run([&] {
            return FileOperations::runRemoval({QFileInfo(root.filePath("out"))}, true, progress, conflicts, cancel);
        });
        QTRY_VERIFY(removal.isFinished());
        QVERIFY(removal.result().isEmpty());
        QVERIFY(!root.exists("out"));
        QVERIFY(temp.remove());
    }
#endif

#ifdef Q_OS_LINUX
    void serverAddresses()
    {
        QCOMPARE(LinuxNetwork::addressPath(" nas "), "//nas");
        QCOMPARE(LinuxNetwork::addressPath("nas/Media Files/"), "//nas/Media Files");
        QCOMPARE(LinuxNetwork::addressPath("\\\\nas\\media\\new"), "//nas/media/new");
        QCOMPARE(LinuxNetwork::addressPath("smb://nas:1445/Media%20Files"), "//nas:1445/Media Files");
        for (const auto *invalid : {"", "//", "ftp://nas", "me@nas", "two words", "nas/../other"})
            QVERIFY2(LinuxNetwork::addressPath(invalid).isEmpty(), invalid);

        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto runtime = qgetenv("XDG_RUNTIME_DIR");
        const auto restore = qScopeGuard([&] { qputenv("XDG_RUNTIME_DIR", runtime); });
        qputenv("XDG_RUNTIME_DIR", temp.path().toUtf8());
        const QString root = temp.filePath("gvfs/smb-share:domain=HOME,port=1445,server=nas,share=media%20files,user=me");
        QVERIFY(QDir().mkpath(root + "/new"));
        QVERIFY(QDir().mkpath(temp.filePath("gvfs/smb-share:server=backup,share=daily")));
        QVERIFY(QDir().mkpath(temp.filePath("gvfs/sftp:host=elsewhere")));
        QCOMPARE(LinuxNetwork::mountedShares().size(), 2);
        QCOMPARE(LinuxNetwork::connectedServers(), QStringList({"backup", "nas:1445"}));
        const auto share = LinuxNetwork::shareForPath(root + "/new");
        QCOMPARE(share.server, "nas:1445");
        QCOMPARE(share.share, "media files");
        QCOMPARE(share.user, "me");
        QCOMPARE(share.domain, "HOME");
        QCOMPARE(share.path, root);
        QCOMPARE(LinuxNetwork::displayPath(root + "/new"), "//nas:1445/media files/new");
        QCOMPARE(DriveBar::mountForPath(root + "/new"), "//nas:1445");
        QVERIFY(isNetworkPath(root));
        QVERIFY(!isNetworkPath(temp.path()));

        // The server list, an open share and its parents need no server when it is already mounted.
        userSettings().setValue("panes/left", root + "/new");
        userSettings().setValue("panes/right", temp.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto panes = window.findChildren<FilePanel *>();
        if (!panes.first()->isAncestorOf(QApplication::focusWidget()))
            panes.swapItemsAt(0, 1);
        QTRY_COMPARE(panes.first()->directory(), root + "/new");
        QVERIFY(panes.first()->openDirectory(".."));
        QTRY_COMPARE(panes.first()->directory(), root);
        QVERIFY(panes.first()->openDirectory("//"));
        QTRY_COMPARE(panes.first()->directory(), "//");
        QCOMPARE(panes.first()->findChild<QTreeView *>()->model()->rowCount(), 2);
        QVERIFY(panes.first()->openDirectory("//NAS:1445/Media Files/new"));
        QTRY_COMPARE(panes.first()->directory(), root + "/new");
        QCOMPARE(panes.last()->directory(), temp.path());
        window.focusActivePanel();
        QTest::keyClick(&window, Qt::Key_Backslash, Qt::ControlModifier);
        QTRY_COMPARE(panes.first()->directory(), root);
    }

    void savedServers()
    {
        for (const auto *address : {"old", "nas/media", "nas"})
            LinuxNetwork::saveConnection(address);
        LinuxNetwork::saveConnection("NAS/media");
        QCOMPARE(LinuxNetwork::savedConnections().size(), 3);
        QCOMPARE(LinuxNetwork::savedConnections().first().address, "NAS/media");
        CommanderWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        bool removed = false;
        QTimer::singleShot(200, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *list = dialog->findChild<QListWidget *>();
            auto *address = dialog->findChildren<QLineEdit *>().first();
            capture(dialog, "connect-server");
            list->setCurrentRow(1);
            const QString selected = address->text();
            QTest::keyClick(list, Qt::Key_Delete);
            for (auto *button : dialog->findChildren<QPushButton *>())
                if (button->text() == "Remove")
                    button->click();
            removed = selected == "nas" && list->count() == 1;
            dialog->resize(760, 520);
            capture(dialog, "connect-server-large");
            dialog->reject();
        });
        connectToServer(window);
        QVERIFY(removed);
        QCOMPARE(LinuxNetwork::savedConnections().size(), 1);
        LinuxNetwork::removeConnection(LinuxNetwork::savedConnections().first().address);
    }

    void unresponsiveServer()
    {
        // Accept the connection without ever answering it.
        const int listener = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        const auto release = qScopeGuard([listener] { ::close(listener); });
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t length = sizeof(address);
        QCOMPARE(::bind(listener, reinterpret_cast<sockaddr *>(&address), length), 0);
        QCOMPARE(::listen(listener, 5), 0);
        QCOMPARE(::getsockname(listener, reinterpret_cast<sockaddr *>(&address), &length), 0);
        QElapsedTimer clock;
        clock.start();
        auto job = QtConcurrent::run([&] {
            return LinuxNetwork::openShare(QString("127.0.0.1:%1").arg(ntohs(address.sin_port)), "none",
                                           [&] { return clock.hasExpired(700); });
        });
        QTRY_VERIFY_WITH_TIMEOUT(job.isFinished(), 4000);
        QVERIFY(!job.result().error.isEmpty());
        QVERIFY(job.result().path.isEmpty());
    }

    void smbShares()
    {
        // Needs a server with the writable share "private" and the shares "other" and "Public Files".
        // An optional share "locked" must reject the user.
        const QString server = qEnvironmentVariable("COMMANDER_SMB_SERVER");
        const QString user = qEnvironmentVariable("COMMANDER_SMB_USER");
        const QString password = qEnvironmentVariable("COMMANDER_SMB_PASSWORD");
        if (server.isEmpty())
            QSKIP("Set COMMANDER_SMB_SERVER, COMMANDER_SMB_USER and COMMANDER_SMB_PASSWORD.");
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", temp.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto panes = window.findChildren<FilePanel *>();
        if (!panes.first()->isAncestorOf(QApplication::focusWidget()))
            panes.swapItemsAt(0, 1);
        auto *panel = panes.first();
        auto *view = panel->findChild<QTreeView *>();
        QTRY_COMPARE(panel->directory(), temp.path());
        const auto cursor = [&] { return view->currentIndex().data(QFileSystemModel::FileNameRole).toString(); };
        const auto find = [&](const QString &name) {
            for (int row = 0; row < view->model()->rowCount(view->rootIndex()); ++row) {
                const auto index = view->model()->index(row, 0, view->rootIndex());
                if (index.data(QFileSystemModel::FileNameRole).toString() == name) {
                    view->setCurrentIndex(index);
                    return true;
                }
            }
            return false;
        };
        const auto serverButton = [&]() -> QToolButton * {
            for (auto *button : panel->findChild<DriveBar *>()->findChildren<QToolButton *>())
                if (button->isVisible() && button->text() == server)
                    return button;
            return nullptr;
        };

        int prompts = 0;
        QTimer answer;
        connect(&answer, &QTimer::timeout, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            if (auto *box = qobject_cast<QMessageBox *>(dialog)) {
                qWarning().noquote() << "Unexpected message:" << box->text();
                return box->reject();
            }
            auto fields = dialog->findChildren<QLineEdit *>();
            QPushButton *ok = nullptr;
            for (auto *button : dialog->findChildren<QPushButton *>())
                if (button->text() == "Connect")
                    ok = button;
            if (!ok)
                return;
            if (dialog->windowTitle() == "Connect to server") {
                fields[0]->setText(server);
                fields[1]->setText(user);
                fields[3]->setText("wrong");
            } else {
                if (++prompts > 2)
                    return dialog->reject();
                capture(dialog, "server-login");
                if (fields[0]->text() != user || ok->isEnabled())
                    return dialog->reject();
                fields[2]->setText(password);
                dialog->findChild<QCheckBox *>()->setChecked(qEnvironmentVariableIsSet("COMMANDER_SMB_KEYRING"));
            }
            ok->click();
        });
        answer.start(50);
        connectToServer(window);
        QTRY_COMPARE_WITH_TIMEOUT(panel->directory(), "//" + server, 10000);
        QCOMPARE(prompts, 1);
        QVERIFY(find("private") && find("other") && find("Public Files"));
        QVERIFY(!find("hidden$"));
        QCOMPARE(LinuxNetwork::savedConnections().size(), 1);
        QCOMPARE(LinuxNetwork::savedConnections().first().user, user);
        userSettings().sync();
        QFile stored(userSettings().fileName());
        QVERIFY(stored.open(QIODevice::ReadOnly));
        QVERIFY(!stored.readAll().contains(password.toUtf8()));
        capture(&window, "server-shares");

        // Opening shares mounts them with the same login.
        for (const QString name : {"Public Files", "private"}) {
            QVERIFY(find(name));
            QTest::keyClick(view, Qt::Key_Return);
            QTRY_VERIFY_WITH_TIMEOUT(LinuxNetwork::shareForPath(panel->directory()).share.compare(name, Qt::CaseInsensitive) == 0, 10000);
            QCOMPARE(prompts, 1);
            if (name == "private")
                break;
            QTest::keyClick(view, Qt::Key_Backspace);
            QTRY_COMPARE_WITH_TIMEOUT(panel->directory(), "//" + server, 10000);
            QCOMPARE(cursor(), name);
        }
        const QString root = panel->directory();
        const auto folder = QtConcurrent::run([root] {
            return LinuxNetwork::readFolder(root, [] { return false; });
        }).result();
        QVERIFY(folder.error.isEmpty() && !folder.entries.isEmpty());
        for (const auto &entry : folder.entries) {
            const QFileInfo item(root + '/' + entry.name);
            QCOMPARE(entry.details.folder, item.isDir());
            QCOMPARE(entry.details.file, item.isFile());
            QCOMPARE(entry.details.executable, executableFile(item));
            if (entry.details.file)
                QCOMPARE(entry.details.size, item.size());
            QCOMPARE(entry.details.modified, item.lastModified());
            QCOMPARE(entry.details.attributes, fileAttributeText(item.absoluteFilePath()));
        }
        QVERIFY(!QtConcurrent::run([root] {
            return LinuxNetwork::readFolder(root + "/missing", [] { return false; });
        }).result().accessible);
        QTRY_VERIFY(serverButton() && serverButton()->isChecked());
        QVERIFY(window.windowTitle().startsWith("//" + server + "/private"));
        capture(&window, "server-share");
        window.resize(880, 540);
        capture(&window, "server-share-small");
        QCOMPARE(panes.last()->directory(), temp.path());

        // File operations go through the share's folder.
        const QString name = "VovaCommander-test.txt";
        QFile sample(temp.filePath(name));
        QVERIFY(sample.open(QIODevice::WriteOnly) && sample.write("contents") == 8);
        sample.close();
        FileOperations::TransferProgress progress;
        FileConflicts conflicts(&window, "SMB");
        QStringList answers{"Abort"};
        QTimer errors;
        answerOperation(errors, answers);
        auto copy = QtConcurrent::run([&] {
            return FileOperations::runTransfer({QFileInfo(sample)}, temp.path(), root, name, TransferMode::Copy,
                                               progress, conflicts, [] { return false; });
        });
        QTRY_VERIFY_WITH_TIMEOUT(copy.isFinished(), 10000);
        QVERIFY2(copy.result().failures.isEmpty(), qPrintable(copy.result().failures.join('\n')));
        QCOMPARE(answers.size(), 1);
        answers.clear();
        panel->refresh();
        QTRY_VERIFY(find(name));
        const QString renamed = root + "/VovaCommander-renamed.txt";
        QCOMPARE(tryDirectRename(root + '/' + name, renamed).status, RenameStatus::Renamed);
        QFile output(renamed);
        QVERIFY(output.open(QIODevice::ReadOnly));
        QCOMPARE(output.readAll(), "contents");
        output.close();
        QVERIFY(output.remove());

        // Scans, searches and transfer plans read whole folders. Compare them with a local copy.
        QDir tree(temp.filePath("tree"));
        QVERIFY(tree.mkpath("deep/er") && tree.mkpath("empty"));
        for (const QString path : {"one.txt", "two.dat", "three.txt", "four.txt", "deep/five.txt", "deep/er/six, 7%.txt"}) {
            QFile file(tree.filePath(path));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write(QByteArray(path.size() * 10, 'x'));
        }
        const auto transfer = [&](const QFileInfoList &items, const QString &source, const QString &target) {
            FileOperations::TransferProgress state;
            auto job = QtConcurrent::run([&] {
                return FileOperations::runTransfer(items, source, target, {}, TransferMode::Copy, state, conflicts,
                                                   [] { return false; });
            });
            QDeadlineTimer limit(15000);
            while (!job.isFinished() && !limit.hasExpired())
                QTest::qWait(20);
            job.waitForFinished();
            return job.result().failures;
        };
        const auto removeTree = qScopeGuard([&] { QDir(root + "/tree").removeRecursively(); });
        QCOMPARE(transfer({QFileInfo(tree.path())}, temp.path(), root), QStringList());
        const auto never = [] { return false; };
        const auto local = scanDirectory(tree.path(), never);
        const auto remote = scanDirectory(root + "/tree", never);
        QCOMPARE(remote.folders, 3);
        QCOMPARE(remote.folders, local.folders);
        QCOMPARE(remote.files, local.files);
        QCOMPARE(remote.bytes, local.bytes);
        QVERIFY(!remote.incomplete);
        QVERIFY(scanDirectory(root + "/missing", never).incomplete);
        SpaceTree map;
        map.scan(root + "/tree", std::atomic_bool(false));
        QCOMPARE(map.errors, 0);
        QCOMPARE(map.progress.files.load(), local.files);
        QCOMPARE(map.progress.folders.load(), local.folders);
        QCOMPARE(map.root.logicalBytes, local.bytes);
        // The map shows the allocated sizes that the mounted folder reports.
        qint64 allocated = 0;
        QDirIterator files(root + "/tree", QDir::Files, QDirIterator::Subdirectories);
        while (files.hasNext()) {
            struct stat info{};
            QCOMPARE(::stat(QFile::encodeName(files.next()).constData(), &info), 0);
            allocated += qint64(info.st_blocks) * 512;
        }
        QCOMPARE(map.root.bytes, allocated);

        QVERIFY(QDir(temp.path()).mkdir("back") && QDir(temp.path()).mkdir("flat"));
        QCOMPARE(transfer({QFileInfo(root + "/tree")}, root, temp.filePath("back")), QStringList());
        const auto returned = scanDirectory(temp.filePath("back/tree"), never);
        QCOMPARE(returned.folders, local.folders);
        QCOMPARE(returned.files, local.files);
        QCOMPARE(returned.bytes, local.bytes);
        const auto flat = QDir(root + "/tree").entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot);
        QCOMPARE(flat.size(), 6);
        QCOMPARE(transfer(flat, root + "/tree", temp.filePath("flat")), QStringList());
        QCOMPARE(scanDirectory(temp.filePath("flat"), never).bytes, local.bytes);
        QCOMPARE(QFileInfo(temp.filePath("flat/deep/er/six, 7%.txt")).size(), 190);

        // Copies talk to GVfs directly. Check contents, existing names, cancellation and moves in both directions.
        const auto contents = [](const QString &path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("unreadable");
        };
        QByteArray large(5 * 1024 * 1024 + 123, Qt::Uninitialized);
        for (qsizetype i = 0; i < large.size(); ++i)
            large[i] = char(i * 31 + i / 4096);
        QFile big(temp.filePath("big"));
        QVERIFY(big.open(QIODevice::WriteOnly) && big.write(large) == large.size());
        big.close();
        const auto ignore = [](qint64) {};
        const QString remoteBig = root + "/tree/big";
        qint64 reported = 0;
        QCOMPARE(transferFile(big.fileName(), remoteBig, never, [&](qint64 bytes) { reported = bytes; }), QString());
        QCOMPARE(reported, large.size());
        QCOMPARE(contents(remoteBig), large);
        QVERIFY(!transferFile(temp.filePath("tree/one.txt"), remoteBig, never, ignore).isEmpty());
        QVERIFY(!transferFile(root + "/tree/missing", temp.filePath("missing"), never, ignore).isEmpty());
        QVERIFY(!QFileInfo::exists(temp.filePath("missing")));
        QCOMPARE(transferFile(remoteBig, temp.filePath("big-back"), never, ignore), QString());
        QCOMPARE(contents(temp.filePath("big-back")), large);
        QCOMPARE(QFileInfo(temp.filePath("big-back")).permissions(), QFileInfo(remoteBig).permissions());
        bool stop = false;
        for (const QString target : {root + "/tree/stopped", temp.filePath("stopped")}) {
            stop = false;
            transferFile(target.startsWith(root) ? big.fileName() : remoteBig, target, [&] { return stop; },
                         [&](qint64) { stop = true; });
            QVERIFY(stop);
            QVERIFY(!QDir(QFileInfo(target).path()).entryList(QDir::Files).contains("stopped"));
        }
        QVERIFY(!removeFolder(root + "/tree").isEmpty());
        QVERIFY(!createFolder(root + "/tree").isEmpty());
        QCOMPARE(removeFile(remoteBig), QString());
        QVERIFY(!removeFile(remoteBig).isEmpty());

        // Names that differ only in case belong to one file on the server.
        QDir twins(temp.filePath("twins"));
        QVERIFY(twins.mkpath("sub"));
        for (const QString name : {"sub/Name", "sub/name", "other"}) {
            QFile file(twins.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly) && file.write("x") == 1);
        }
        const auto move = [&](const QString &item, const QString &target) {
            FileOperations::TransferProgress state;
            FileConflicts answers(&window, "Move");
            QStringList replies{"Skip"};
            QTimer timer;
            answerOperation(timer, replies);
            auto job = QtConcurrent::run([&] {
                return FileOperations::runTransfer({QFileInfo(item)}, QFileInfo(item).path(), target, {},
                                                   TransferMode::Move, state, answers, never);
            });
            QDeadlineTimer limit(15000);
            while (!job.isFinished() && !limit.hasExpired())
                QTest::qWait(20);
            job.waitForFinished();
            return job.result();
        };
        const auto moved = move(twins.path(), root + "/tree");
        QCOMPARE(moved.failures, QStringList());
        QCOMPARE(moved.skippedFiles.size(), 1);
        QCOMPARE(twins.entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList("sub"));
        QCOMPARE(QDir(twins.filePath("sub")).entryList(QDir::Files).size(), 1);
        QVERIFY(QDir(temp.path()).mkdir("moved"));
        QCOMPARE(move(root + "/tree/twins", temp.filePath("moved")).failures, QStringList());
        QCOMPARE(scanDirectory(temp.filePath("moved/twins"), never).files, 2);
        QVERIFY(!QDir(root + "/tree").entryList(QDir::Dirs).contains("twins"));

        QVERIFY(panel->openDirectory(root + "/tree"));
        QTRY_COMPARE(panel->directory(), root + "/tree");
        QTimer searching;
        bool started = false;
        connect(&searching, &QTimer::timeout, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog || dialog->windowTitle() != "Find files")
                return;
            QPushButton *go = nullptr, *feed = nullptr;
            for (auto *button : dialog->findChildren<QPushButton *>()) {
                if (button->text() == "Search")
                    go = button;
                if (button->text() == "Files to listbox")
                    feed = button;
            }
            if (!started) {
                started = true;
                for (auto *edit : dialog->findChildren<QLineEdit *>())
                    if (edit->placeholderText().startsWith("Name fragment"))
                        edit->setText("*.txt");
                go->click();
            } else if (feed->isEnabled()) {
                feed->click();
            }
        });
        searching.start(50);
        // Offscreen windows can lose activation, so run the shortcut itself.
        QShortcut *findShortcut = nullptr;
        for (auto *shortcut : window.findChildren<QShortcut *>())
            if (shortcut->key() == QKeySequence(Qt::ALT | Qt::Key_F7))
                findShortcut = shortcut;
        QVERIFY(findShortcut);
        QVERIFY(QMetaObject::invokeMethod(findShortcut, "activated"));
        searching.stop();
        QVERIFY(panel->resultView());
        QCOMPARE(view->model()->rowCount(view->rootIndex()), 5);
        QVERIFY(find("six, 7%.txt"));
        const auto sizeCell = view->currentIndex().siblingAtColumn(int(FilePanel::SortColumn::Size));
        QCOMPARE(sizeCell.data().toString(), formatByteCount(190));
        QTRY_VERIFY(view->currentIndex().siblingAtColumn(int(FilePanel::SortColumn::Attributes)).data().toString().startsWith("-rw"));
        capture(&window, "share-results");

        QFileInfoList unwanted;
        for (const QString name : {"deep", "one.txt", "two.dat", "three.txt", "gone.txt"})
            unwanted.append(QFileInfo(root + "/tree/" + name));
        const auto remove = [&](const CancellationCheck &cancel) {
            FileOperations::TransferProgress state;
            FileConflicts answers(&window, "Delete");
            auto job = QtConcurrent::run([&] {
                return FileOperations::runRemoval(unwanted, true, state, answers, cancel);
            });
            QDeadlineTimer limit(15000);
            while (!job.isFinished() && !limit.hasExpired()) {
                if (auto *dialog = QApplication::activeModalWidget())
                    QTest::keyClick(dialog, Qt::Key_S);
                QTest::qWait(20);
            }
            job.waitForFinished();
            return std::pair(job.result(), state.snapshot());
        };
        const auto canceled = remove([] { return true; });
        QCOMPARE(canceled.second.completedFiles, 0);
        QCOMPARE(scanDirectory(root + "/tree", never).files, local.files);
        const auto removal = remove(never);
        QCOMPARE(removal.first.size(), 1);
        QVERIFY(removal.first.first().contains("gone.txt"));
        QCOMPARE(removal.second.totalFiles, 5);
        QCOMPARE(removal.second.completedFiles, 5);
        QCOMPARE(removal.second.totalBytes, local.bytes - 80);
        QCOMPARE(QDir(root + "/tree").entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList({"empty", "four.txt"}));

        serverButton()->click();
        QTRY_COMPARE_WITH_TIMEOUT(panel->directory(), "//" + server, 10000);
        QTest::keyClick(view, Qt::Key_Backspace);
        QTRY_COMPARE(panel->directory(), "//");
        QCOMPARE(cursor(), server);
        QVERIFY(!find(".."));
        capture(&window, "connected-servers");

        // A share that rejects the server's login asks for another one without affecting other shares.
        QVERIFY(panel->openDirectory("//" + server));
        QTRY_COMPARE_WITH_TIMEOUT(panel->directory(), "//" + server, 10000);
        if (find("locked")) {
            QTest::keyClick(view, Qt::Key_Return);
            QTRY_COMPARE_WITH_TIMEOUT(prompts, 3, 10000);
            QTRY_VERIFY(!QApplication::activeModalWidget());
            QCOMPARE(panel->directory(), "//" + server);
            QCOMPARE(LinuxNetwork::knownLogin(server, "private").password, password);
            prompts = 1;
        }

        // A share that was disconnected outside the application reconnects.
        QCOMPARE(QProcess::execute("gio", {"mount", "-u", "smb://" + user + "@" + server + "/private"}), 0);
        QVERIFY(panel->openDirectory(root));
        QTRY_COMPARE_WITH_TIMEOUT(panel->directory(), root, 10000);
        QCOMPARE(prompts, 1);

        if (qEnvironmentVariableIsSet("COMMANDER_SMB_KEYRING")) {
            // Forget the password in memory. The keyring must supply it.
            QCOMPARE(QProcess::execute("gio", {"mount", "-u", "smb://" + user + "@" + server + "/private"}), 0);
            LinuxNetwork::setLogin(server, {}, {user, {}, {}});
            LinuxNetwork::setLogin(server, "private", {user, {}, {}});
            QVERIFY(panel->openDirectory("//" + server + "/private"));
            QTRY_COMPARE_WITH_TIMEOUT(panel->directory(), root, 10000);
            QCOMPARE(prompts, 1);
        }
    }
#endif

    void oppositeFolder()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkpath("left/child"));
        QVERIFY(root.mkdir("right"));
        userSettings().setValue("panes/left", root.filePath("left"));
        userSettings().setValue("panes/right", root.filePath("right"));
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *left = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(left);
        auto panels = window.findChildren<FilePanel *>();
        panels.removeOne(left);
        QCOMPARE(panels.size(), 1);
        auto *right = panels.first();
        QTRY_COMPARE(left->directory(), root.filePath("left"));
        QTRY_COMPARE(right->directory(), root.filePath("right"));
        QCOMPARE(view->currentIndex().data(QFileSystemModel::FileNameRole).toString(), "..");
        QTest::keyClick(view, Qt::Key_Right, Qt::ControlModifier);
        QTRY_COMPARE(right->directory(), root.filePath("left"));
        QVERIFY(view->hasFocus());
        capture(&window, "same-folder");

        QTest::keyClick(view, Qt::Key_Down);
        QTest::keyClick(view, Qt::Key_Right, Qt::ControlModifier);
        QTRY_COMPARE(right->directory(), root.filePath("left/child"));
        QCOMPARE(left->directory(), root.filePath("left"));
        QTest::keyClick(view, Qt::Key_Left, Qt::ControlModifier);
        QTRY_COMPARE(left->directory(), root.filePath("left/child"));
        QVERIFY(view->hasFocus());
    }

    void moveCursor()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkdir("in"));
        QVERIFY(root.mkdir("out"));
        for (const auto name : {"a", "b", "c", "d"}) {
            QFile file(root.filePath(QStringLiteral("in/") + name));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        userSettings().setValue("panes/left", root.filePath("in"));
        userSettings().setValue("panes/right", root.filePath("out"));
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *source = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(source);
        QTRY_COMPARE(source->directory(), root.filePath("in"));
        source->focusCreatedFolder(source->directory(), "b");
        QTRY_COMPARE(source->currentItem().fileName(), "b");
        source->filesDropped({source->currentItem()}, root.filePath("out"), true);
        QTRY_VERIFY(root.exists("out/b"));
        QTRY_COMPARE(source->currentItem().fileName(), "c");
        capture(&window, "move-next");

        QTest::keyClick(view, Qt::Key_End);
        QCOMPARE(source->currentItem().fileName(), "d");
        source->filesDropped({source->currentItem()}, root.filePath("out"), true);
        QTRY_VERIFY(root.exists("out/d"));
        QTRY_COMPARE(source->currentItem().fileName(), "c");
        QVERIFY(root.remove("in/c"));
        source->refresh();
        QTRY_COMPARE(source->currentItem().fileName(), "a");
        QVERIFY(root.remove("in/a"));
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 1);
        QCOMPARE(view->currentIndex().row(), 0);
    }

    void transferMarks_data()
    {
        QTest::addColumn<bool>("move");
        QTest::addColumn<bool>("queued");
        QTest::newRow("copy") << false << false;
        QTest::newRow("move") << true << false;
        QTest::newRow("queued copy") << false << true;
    }

    void transferMarks()
    {
        QFETCH(bool, move);
        QFETCH(bool, queued);
        QTemporaryDir temp;
        QDir root(temp.path());
        QVERIFY(temp.isValid());
        QVERIFY(root.mkdir("in"));
        QVERIFY(root.mkdir("out"));
        for (const auto name : {"in/first.txt", "in/second.txt", "out/second.txt"}) {
            QFile file(root.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        userSettings().setValue("panes/left", root.filePath("in"));
        userSettings().setValue("panes/right", root.filePath("out"));
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *source = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(source);
        auto panels = window.findChildren<FilePanel *>();
        panels.removeOne(source);
        QCOMPARE(panels.size(), 1);
        auto *dest = panels.first()->findChild<QTreeView *>();
        QVERIFY(dest);
        QTRY_COMPARE(source->directory(), root.filePath("in"));
        QTRY_COMPARE(panels.first()->directory(), root.filePath("out"));
        view->selectAll();
        QCOMPARE(source->markedItems().size(), 2);
        const auto rows = [](QTreeView *tree) { return tree->model()->rowCount(tree->rootIndex()); };
        const int before = rows(dest);
        const auto items = source->markedItems();
        if (queued) {
            if (items.first().fileName() == "second.txt")
                QVERIFY(root.rename("out/second.txt", "out/first.txt"));
            QTimer poll;
            connect(&poll, &QTimer::timeout, &poll, [&] {
                if (auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget())) {
                    for (auto *button : dialog->findChildren<QPushButton *>()) {
                        if (button->text() == "F2 Queue" && button->isVisible() && button->isEnabled()) {
                            poll.stop();
                            button->click();
                            return;
                        }
                    }
                }
            });
            poll.start(20);
            QTest::keyClick(view, Qt::Key_F5);
        } else {
            source->filesDropped({QFileInfo(root.filePath("in/first.txt")), QFileInfo(root.filePath("in/second.txt"))},
                                 root.filePath("out"), move);
        }
        QTRY_VERIFY(QApplication::activeModalWidget());
        if (queued) {
            QTRY_VERIFY(source->markedItems().isEmpty());
        } else {
            QTRY_COMPARE(source->markedItems().size(), 1);
            QCOMPARE(source->markedItems().first().fileName(), "second.txt");
        }
        QVERIFY(root.exists("out/first.txt"));
        QCOMPARE(root.exists("in/first.txt"), !move);
        QTRY_COMPARE(rows(dest), before + (queued ? 1 : 0));
        QCOMPARE(rows(view), before + 1);
        capture(&window, queued ? "queued-marks" : move ? "move-marks" : "copy-marks");
        if (queued) {
            // Re-mark both files while the queued job is paused at the conflict.
            view->selectAll();
            QCOMPARE(source->markedItems().size(), 2);
        }
        QTimer timer;
        QStringList answers{"Skip", "Summary"};
        answerOperation(timer, answers);
        QTRY_VERIFY(answers.isEmpty());
        QTRY_COMPARE(rows(dest), before + 1);
        QTRY_COMPARE(rows(view), before + (move ? 0 : 1));
        QCOMPARE(source->markedItems().size(), queued ? 2 : 1);
        if (!queued)
            QCOMPARE(source->markedItems().first().fileName(), "second.txt");
    }

    void clipboardTransfer_data()
    {
        QTest::addColumn<bool>("cut");
        QTest::newRow("copy") << false;
        QTest::newRow("cut") << true;
    }

    void clipboardTransfer()
    {
        QFETCH(bool, cut);
        QTemporaryDir source, destination;
        QVERIFY(source.isValid() && destination.isValid());
        const auto read = [](const QString &path) {
            QFile file(path);
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
        };
        QFile original(source.filePath("report.txt"));
        QVERIFY(original.open(QIODevice::WriteOnly));
        original.write("original");
        original.close();
        QFile existing(destination.filePath("report.txt"));
        QVERIFY(existing.open(QIODevice::WriteOnly));
        existing.write("existing");
        existing.close();
        userSettings().setValue("panes/left", source.path());
        userSettings().setValue("panes/right", destination.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), source.path());
        panel->focusCreatedFolder(source.path(), "report.txt");
        QTRY_COMPARE(panel->currentItem().fileName(), "report.txt");

        auto *clipboard = QApplication::clipboard();
        auto *saved = new QMimeData;
        if (const auto *previous = clipboard->mimeData()) {
            for (const auto &format : previous->formats())
                saved->setData(format, previous->data(format));
        }
        const auto restore = qScopeGuard([&] {
            if (!clipboard->mimeData() || clipboard->mimeData()->formats().isEmpty()
                || clipboard->mimeData()->urls() == QList<QUrl>{QUrl::fromLocalFile(original.fileName())})
                clipboard->setMimeData(saved);
            else
                delete saved;
        });
        QTest::keyClick(view, cut ? Qt::Key_X : Qt::Key_C, Qt::ControlModifier);
        const QList<QUrl> urls{QUrl::fromLocalFile(original.fileName())};
        QCOMPARE(clipboard->mimeData()->urls(), urls);
        auto panes = window.findChildren<FilePanel *>();
        panes.removeAll(panel);
        QCOMPARE(panes.size(), 1);
        auto *target = panes.first()->findChild<QTreeView *>();
        QVERIFY(target);
        QTRY_COMPARE(panes.first()->directory(), destination.path());
        if (cut) {
            QCOMPARE(read(original.fileName()), "original");
#ifdef Q_OS_WIN
            // Check the actual Shell clipboard, not just the Qt MIME object.
            QVERIFY(IsClipboardFormatAvailable(CF_HDROP));
            const auto format = RegisterClipboardFormatW(L"Preferred DropEffect");
            QVERIFY(IsClipboardFormatAvailable(format));
            {
                QVERIFY(OpenClipboard(nullptr));
                const auto close = qScopeGuard([] { CloseClipboard(); });
                const auto data = GetClipboardData(format);
                QVERIFY(data && GlobalSize(data) >= sizeof(DWORD));
                const auto *value = static_cast<const DWORD *>(GlobalLock(data));
                QVERIFY(value);
                const DWORD effect = *value;
                GlobalUnlock(data);
                QCOMPARE(effect, DWORD(2));
            }
#endif
            QTest::keyClick(view, Qt::Key_V, Qt::ControlModifier);
            QVERIFY(!QApplication::activeModalWidget());
            QCOMPARE(read(original.fileName()), "original");
            QVERIFY(!QFileInfo::exists(source.filePath("report (2).txt")));
            QTRY_VERIFY(view->hasFocus());
            QTest::keyClick(view, Qt::Key_Tab);
            QTRY_VERIFY(target->hasFocus());
            QTimer timer;
            QStringList answers{"Skip", "Summary", "Overwrite"};
            answerOperation(timer, answers);
            QTest::keyClick(target, Qt::Key_V, Qt::ControlModifier);
            QTRY_COMPARE(answers.size(), 1);
            QCOMPARE(read(existing.fileName()), "existing");
            QCOMPARE(read(original.fileName()), "original");
            QCOMPARE(clipboard->mimeData()->urls(), urls);
            QTRY_VERIFY(target->hasFocus());
            QTest::keyClick(target, Qt::Key_V, Qt::ControlModifier);
            QTRY_VERIFY(answers.isEmpty());
            QTRY_VERIFY(!original.exists());
            QCOMPARE(read(existing.fileName()), "original");
            QTRY_VERIFY(!clipboard->mimeData() || clipboard->mimeData()->urls().isEmpty());
            return;
        }
        for (int i : {2, 3}) {
            QTest::keyClick(view, Qt::Key_V, Qt::ControlModifier);
            QTRY_COMPARE(read(source.filePath(QString("report (%1).txt").arg(i))), "original");
            QVERIFY(!QApplication::activeModalWidget());
        }
        QTRY_VERIFY(view->hasFocus());
        QTest::keyClick(view, Qt::Key_Tab);
        QTRY_VERIFY(target->hasFocus());
        QTest::keyClick(target, Qt::Key_V, Qt::ControlModifier);
        QTRY_VERIFY(QApplication::activeModalWidget());
        auto *dialog = QApplication::activeModalWidget();
        QCOMPARE(dialog->windowTitle(), "Destination file already exists");
        capture(dialog, "paste-conflict");
        QTest::keyClick(dialog->windowHandle(), Qt::Key_R);
        QTRY_COMPARE(read(destination.filePath("report (2).txt")), "original");
        QCOMPARE(read(existing.fileName()), "existing");
        QCOMPARE(read(original.fileName()), "original");
    }

    void duplicateFile_data()
    {
        QTest::addColumn<QString>("name");
        QTest::addColumn<QString>("selected");
        QTest::addColumn<bool>("folder");
        QTest::newRow("file") << QString("original.final.txt") << QString("original.final") << false;
        QTest::newRow("extensionless") << QString("README") << QString("README") << false;
        QTest::newRow("folder") << QString("original.folder") << QString("original.folder") << true;
    }

    void duplicateFile()
    {
        QFETCH(QString, name);
        QFETCH(QString, selected);
        QFETCH(bool, folder);
        QTemporaryDir temp, other;
        QVERIFY(temp.isValid() && other.isValid());
        const QString child = folder ? QStringLiteral("/inner/data.txt") : QString();
        if (folder)
            QVERIFY(QDir(temp.path()).mkpath(name + "/inner"));
        QVERIFY(QFile(temp.filePath("marked.txt")).open(QIODevice::WriteOnly));
        QFile file(temp.filePath(name + child));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("original data");
        file.close();
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", other.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), temp.path());
        panel->focusCreatedFolder(temp.path(), name);
        QTRY_COMPARE(panel->currentItem().fileName(), name);
        const bool mark = name != "README";
        if (mark) {
            QTest::keyClick(view, Qt::Key_Insert);
            panel->focusCreatedFolder(temp.path(), name);
            QTRY_COMPARE(panel->currentItem().fileName(), name);
            QCOMPARE(panel->markedItems().size(), 1);
        }
        QTest::keyClick(view, Qt::Key_F6, Qt::ShiftModifier);
        QTRY_VERIFY(qobject_cast<QLineEdit *>(QApplication::focusWidget()));
        auto *editor = qobject_cast<QLineEdit *>(QApplication::focusWidget());
        QCOMPARE(editor->text(), name);
        QCOMPARE(editor->selectedText(), selected);
        QTest::keyClick(window.windowHandle(), Qt::Key_Escape);
        QTRY_VERIFY(view->hasFocus());
        if (mark) {
            panel->focusCreatedFolder(temp.path(), "marked.txt");
            QTRY_COMPARE(panel->currentItem().fileName(), "marked.txt");
        }
        const QString expected = "duplicate" + name.mid(selected.size());
        QString initial, selection;
        QTimer poll;
        connect(&poll, &QTimer::timeout, &poll, [&] {
            auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            if (!dialog || !dialog->isActiveWindow())
                return;
            poll.stop();
            auto *edit = dialog->findChild<QLineEdit *>();
            initial = dialog->textValue();
            selection = edit->selectedText();
            const auto shot = QString("duplicate-%1").arg(QTest::currentDataTag());
            capture(dialog, shot);
            dialog->resize(420, dialog->height());
            capture(dialog, shot + "-small");
            QTest::keyClicks(edit, "duplicate");
            if (dialog->textValue() == expected)
                dialog->accept();
            else
                dialog->reject();
        });
        poll.start(20);
        QTest::keyClick(view, Qt::Key_F5, Qt::ShiftModifier);
        QCOMPARE(initial, name);
        QCOMPARE(selection, selected);
        QFile duplicate(temp.filePath(expected + child));
        QTRY_COMPARE(duplicate.size(), file.size());
        QVERIFY(duplicate.open(QIODevice::ReadOnly));
        QCOMPARE(duplicate.readAll(), "original data");
        QVERIFY(file.exists());
        QVERIFY(!QFile::exists(other.filePath(expected)));
        QTRY_VERIFY(panel->markedItems().isEmpty());
        QTRY_VERIFY(view->hasFocus());
        view->selectAll();
        QTRY_VERIFY(panel->markedItems().size() > 1);
        initial.clear();
        poll.start(20);
        QTest::keyClick(view, Qt::Key_F5, Qt::ShiftModifier);
        poll.stop();
        QVERIFY(initial.isEmpty());
        QTest::keyClick(view, Qt::Key_F6, Qt::ShiftModifier);
        QVERIFY(view->hasFocus());
        QVERIFY(!QApplication::activeModalWidget());

        view->clearSelection();
        panel->focusCreatedFolder(temp.path(), name);
        QTRY_COMPARE(panel->currentItem().fileName(), name);
        QTest::keyClick(view, Qt::Key_Insert);
        panel->focusCreatedFolder(temp.path(), "marked.txt");
        QTRY_COMPARE(panel->currentItem().fileName(), "marked.txt");
        QCOMPARE(panel->markedItems().size(), 1);
        QString title;
        QTimer moveDialog;
        connect(&moveDialog, &QTimer::timeout, &moveDialog, [&] {
            auto *dialog = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            if (!dialog || !dialog->isActiveWindow())
                return;
            moveDialog.stop();
            auto *edit = dialog->findChild<QLineEdit *>();
            title = dialog->windowTitle();
            initial = edit->text();
            selection = edit->selectedText();
            const auto shot = QString("move-name-%1").arg(QTest::currentDataTag());
            capture(dialog, shot);
            dialog->resize(420, dialog->height());
            capture(dialog, shot + "-small");
            QTest::keyClicks(edit, "renamed");
            dialog->accept();
        });
        moveDialog.start(20);
        QTest::keyClick(view, Qt::Key_F6, Qt::ShiftModifier);
        QCOMPARE(title, "Move items");
        QCOMPARE(initial, name);
        QCOMPARE(selection, selected);
        QTRY_VERIFY(QFile::exists(temp.filePath("renamed" + name.mid(selected.size()) + child)));
        QVERIFY(!file.exists());
        QVERIFY(QFile::exists(temp.filePath("marked.txt")));
        QTRY_VERIFY(panel->markedItems().isEmpty());
    }

    void nonemptyFolderConfirmation_data()
    {
        QTest::addColumn<bool>("permanent");
        QTest::newRow("permanent") << true;
        if (QFile::supportsMoveToTrash())
            QTest::newRow("trash") << false;
    }

    void nonemptyFolderConfirmation()
    {
        QFETCH(bool, permanent);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QVERIFY(QDir(temp.path()).mkpath("folder/child"));
        userSettings().setValue("panes/left", temp.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), temp.path());
        panel->focusCreatedFolder(temp.path(), "folder");
        QTRY_COMPARE(panel->currentItem().fileName(), "folder");
        QTimer poll;
        int prompts = 0;
        bool yesDefault = false;
        connect(&poll, &QTimer::timeout, &poll, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                return;
            if (++prompts == 1) {
                box->button(QMessageBox::Yes)->click();
            } else {
                capture(box, permanent ? "nonempty-permanent" : "nonempty-trash");
                yesDefault = box->defaultButton() == box->button(QMessageBox::Yes);
                poll.stop();
                QTest::keyClick(box->windowHandle(), Qt::Key_Escape);
            }
        });
        poll.start(20);
        QTest::keyClick(view, Qt::Key_Delete, permanent ? Qt::ShiftModifier : Qt::NoModifier);
        QCOMPARE(prompts, 2);
        QVERIFY(yesDefault);
        QVERIFY(QDir(temp.filePath("folder/child")).exists());
    }

    void spaceAllocation()
    {
        SpaceNode node;
        node.blockSize = 8192;
        node.bytes = 8192;
        node.logicalBytes = 1;
        QVERIFY(!node.showAllocation());
        node.logicalBytes = 16383;
        QVERIFY(!node.showAllocation());
        node.logicalBytes = 16384;
        QVERIFY(node.showAllocation());
        node.bytes = 24576;
        QVERIFY(node.showAllocation());

        node.blockSize = 4096;
        node.bytes = 221184;
        node.logicalBytes = 216736;
        QVERIFY(!node.showAllocation());
        node.logicalBytes = 200000;
        QVERIFY(node.showAllocation());
        node.logicalBytes = 216736;
        node.directory = true;
        QVERIFY(!node.showAllocation());
        constexpr int mib = 1024 * 1024;
        node.bytes = 2 * mib;
        for (int sign : {-1, 1}) {
            node.logicalBytes = node.bytes + sign * (mib - 1);
            QVERIFY(!node.showAllocation());
            node.logicalBytes = node.bytes + sign * mib;
            QVERIFY(node.showAllocation());
        }
        node.blockSize = 2 * mib;
        QVERIFY(!node.showAllocation());

        node.blockSize = 4096;
        node.logicalBytes = 2'608'652'288LL;
        node.bytes = 2'608'656'384LL;
        node.directory = false;
        QVERIFY(!node.showAllocation());
        for (bool folder : {false, true}) {
            node.directory = folder;
            for (int sign : {-1, 1}) {
                node.logicalBytes = 40 * mib;
                node.bytes = node.logicalBytes + sign * (2 * mib - 1);
                QVERIFY(!node.showAllocation());
                node.bytes += sign;
                QVERIFY(node.showAllocation());
                ++node.logicalBytes;
                node.bytes += 1;
                QVERIFY(!node.showAllocation());
            }
        }
#ifdef Q_OS_LINUX
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QFile hole(temp.filePath("unallocated"));
        QVERIFY(hole.open(QIODevice::WriteOnly));
        QVERIFY(hole.resize(1234567890));
        hole.close();
        QFile partial(temp.filePath("partly-sparse"));
        QVERIFY(partial.open(QIODevice::WriteOnly));
        QCOMPARE(partial.write("x"), 1);
        QVERIFY(partial.resize(1024 * 1024));
        partial.close();
        QFile ordinary(temp.filePath("ordinary"));
        QVERIFY(ordinary.open(QIODevice::WriteOnly));
        QCOMPARE(ordinary.write("x"), 1);
        ordinary.close();
        QVERIFY(QFile::link(ordinary.fileName(), temp.filePath("link")));

        SpaceTree tree;
        tree.scan(temp.path(), std::atomic_bool(false));
        QCOMPARE(tree.errors, 0);
        QCOMPARE(tree.progress.files.load(), 3);
        QCOMPARE(tree.root.children.size(), 2u);
        const auto &small = *tree.root.children[0];
        const auto &sparse = *tree.root.children[1];
        QCOMPARE(small.name, "ordinary");
        QCOMPARE(small.logicalBytes, 1);
        QCOMPARE(small.bytes, small.blockSize);
        QVERIFY(!small.showAllocation());
        QCOMPARE(sparse.name, "partly-sparse");
        QCOMPARE(sparse.bytes, small.bytes);
        QCOMPARE(sparse.logicalBytes, 1024 * 1024);
        QVERIFY(sparse.showAllocation());
        QCOMPARE(tree.root.bytes, 2 * small.bytes);
        QCOMPARE(tree.progress.bytes.load(), tree.root.bytes);
        QCOMPARE(tree.root.logicalBytes, 1024 * 1024 + 1);

        SpaceAnalyzer dialog(temp.path(), nullptr);
        dialog.show();
        auto *map = dialog.findChild<QWidget *>("spaceMap");
        QTRY_VERIFY(map->isEnabled());
        const auto tooltip = [&](QPoint point) {
            QHelpEvent event(QEvent::ToolTip, point, map->mapToGlobal(point));
            QApplication::sendEvent(map, &event);
            const auto text = QToolTip::text();
            QToolTip::hideText();
            return text;
        };
        const auto first = tooltip({10, 10});
        QVERIFY(first.contains("1 byte"));
        QVERIFY(!first.contains("Allocated:"));
        const QPoint point(map->width() * 3 / 4, map->height() / 2);
        const auto second = tooltip(point);
        QVERIFY(second.contains("Size: 1.00 MiB"));
        QVERIFY(second.contains("Allocated: " + QLocale::c().formattedDataSize(sparse.bytes, 2)));
        QTest::mouseClick(map, Qt::LeftButton, {}, point);
        QCoreApplication::processEvents();
        capture(&dialog, "space-allocated");
        dialog.resize(520, 420);
        capture(&dialog, "space-allocated-small");
#endif
    }

    void spaceScanProgress()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QVERIFY(QDir(temp.path()).mkpath("child/boundary"));
        const QDir child(temp.filePath("child"));
        QFile data(child.filePath("data"));
        QVERIFY(data.open(QIODevice::WriteOnly));
        QCOMPARE(data.write(QByteArray(4096, 'x')), 4096);
        data.close();
        QFile zero(child.filePath("boundary/zero"));
        QVERIFY(zero.open(QIODevice::WriteOnly));
        zero.close();
        QFile outside(temp.filePath("outside"));
        QVERIFY(outside.open(QIODevice::WriteOnly));
        QCOMPARE(outside.write("1234"), 4);
        outside.close();

        // Root and child take three seconds, the innermost folder exactly two.
        const auto clock = [tick = 0]() mutable {
            const int seconds[] = {0, 0, 1, 3, 3, 3};
            return std::chrono::steady_clock::time_point{} + std::chrono::seconds(seconds[tick++]);
        };
        SpaceAnalyzer first(temp.path(), nullptr, clock);
        first.show();
        QCOMPARE(first.findChild<QProgressBar *>()->maximum(), 0);
        QTRY_VERIFY(first.findChild<QWidget *>("spaceMap")->isEnabled());
        first.close();

        SpaceAnalyzer root(temp.path(), nullptr);
        root.show();
        QCOMPARE(root.findChild<QProgressBar *>()->maximum(), 100);
        QTRY_VERIFY(root.findChild<QWidget *>("spaceMap")->isEnabled());
        root.close();
        SpaceAnalyzer boundary(child.filePath("boundary"), nullptr);
        boundary.show();
        QCOMPARE(boundary.findChild<QProgressBar *>()->maximum(), 0);
        QTRY_VERIFY(boundary.findChild<QWidget *>("spaceMap")->isEnabled());
        boundary.close();

        QVERIFY(zero.remove());
        const auto slow = [tick = 0]() mutable {
            return std::chrono::steady_clock::time_point{} + std::chrono::seconds(3 * tick++);
        };
        SpaceAnalyzer repeat(child.path() + "/", nullptr, slow);
        repeat.show();
        const auto contains = [&](const QString &text) {
            for (auto *label : repeat.findChildren<QLabel *>())
                if (label->text().contains(text))
                    return true;
            return false;
        };
        QVERIFY(contains("Last scan    Files  2     Folders  1     Allocated  4.00 KiB"));
        // Sample the worker totals before the queued completion switches to the map.
        repeat.findChild<QFutureWatcherBase *>()->waitForFinished();
        auto *timer = repeat.findChild<QTimer *>("spaceRefresh");
        QVERIFY(timer);
        QVERIFY(QMetaObject::invokeMethod(timer, "timeout"));
        QCOMPARE(repeat.findChild<QProgressBar *>()->value(), 66);
        QVERIFY(contains("Allocated  4.00 KiB"));
        capture(&repeat, "scan-progress");
        repeat.resize(460, 320);
        capture(&repeat, "scan-progress-small");
        for (auto *button : repeat.findChildren<QPushButton *>())
            if (button->text() == "Cancel")
                button->click();
        QVERIFY(!repeat.isVisible());
        QCoreApplication::processEvents();
        QVERIFY(!repeat.findChild<QWidget *>("spaceMap")->isEnabled());

        SpaceAnalyzer retry(child.path(), nullptr);
        retry.show();
        QVERIFY(retry.findChild<QProgressBar *>()->maximum() == 100);
        retry.findChild<QFutureWatcherBase *>()->waitForFinished();
        QVERIFY(QMetaObject::invokeMethod(retry.findChild<QTimer *>("spaceRefresh"), "timeout"));
        QCOMPARE(retry.findChild<QProgressBar *>()->value(), 66);
        QTRY_VERIFY(retry.findChild<QWidget *>("spaceMap")->isEnabled());
    }

    void spaceMaximize()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QWidget owner;
        owner.show();
        SpaceAnalyzer dialog(temp.path(), &owner);
        QCOMPARE(dialog.windowType(), Qt::Window);
        QVERIFY(dialog.windowFlags().testFlag(Qt::WindowMaximizeButtonHint));
        dialog.show();
        QVERIFY(QTest::qWaitForWindowExposed(&dialog));
        QTRY_VERIFY(dialog.findChild<QWidget *>("spaceMap")->isEnabled());
        const auto normal = dialog.size();
        capture(&dialog, "space-normal");
        dialog.showMaximized();
        QTRY_VERIFY(dialog.isMaximized());
        if (qEnvironmentVariableIsSet("COMMANDER_TEST_WINDOW_MANAGER"))
            QTRY_VERIFY(dialog.width() > normal.width() || dialog.height() > normal.height());
        capture(&dialog, "space-maximized");
        dialog.showNormal();
        QTRY_VERIFY(!dialog.isMaximized());
        QTRY_COMPARE(dialog.size(), normal);
    }

    void spaceViewport()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QFile file(temp.filePath("map.dat"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(QByteArray(4096, 'x')), 4096);
        file.close();
        SpaceAnalyzer dialog(temp.path(), nullptr);
        dialog.show();
        auto *map = dialog.findChild<QWidget *>("spaceMap");
        auto *path = dialog.findChild<QLineEdit *>("spaceSelection");
        QVERIFY(map && path);
        QTRY_VERIFY(map->hasFocus());
        const auto original = map->grab().toImage();
        const auto pan = [&](Qt::MouseButton button, int distance) {
            const QPoint start((map->width() - distance)/2, map->height()/2);
            const auto end = start + QPoint(distance, 0);
            QTest::mousePress(map, button, {}, start);
            QTest::mouseMove(map, end);
            QTest::mouseRelease(map, button, {}, end);
        };
        const auto zoomOut = [&] {
            const QPoint anchor(8, 8);
            QWheelEvent event(anchor, map->mapToGlobal(anchor), {}, QPoint(0, -2400),
                              Qt::NoButton, {}, Qt::NoScrollPhase, false);
            QApplication::sendEvent(map, &event);
        };
        const auto checkOverview = [&] {
            const auto image = map->grab().toImage();
            const auto outside = image.pixel(0, 0);
            QRect content;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x)
                    if (image.pixel(x, y) != outside)
                        content |= QRect(x, y, 1, 1);
            QVERIFY((content.center() - image.rect().center()).manhattanLength() <= 2);
            QVERIFY(qAbs(qMax(content.width(), content.height()) - 200*image.devicePixelRatio()) <= 2);
        };
        QTest::mouseClick(map, Qt::MiddleButton);
        QVERIFY(path->text().isEmpty());
        for (auto button : {Qt::MiddleButton, Qt::LeftButton}) {
            const int distance = map->width()*3/4;
            for (int i = 0; i < 3; ++i)
                pan(button, distance);
            QVERIFY(path->text().isEmpty());
            const auto blank = map->grab().toImage();
            QCOMPARE(blank.pixel(0, 0), blank.pixel(blank.rect().center()));
            // The 4x workspace stops the map at 1.5 widths from fit.
            pan(button, -distance);
            const auto edge = map->grab().toImage();
            QCOMPARE(edge.pixel(0, 0), blank.pixel(0, 0));
            QVERIFY(edge.pixel(edge.width()-10, 10) != blank.pixel(0, 0));
            pan(button, distance);
            zoomOut();
            checkOverview();
            QCoreApplication::processEvents();
            capture(&dialog, "space-overview");
            QTest::keyClick(map, Qt::Key_0);
            QCOMPARE(map->grab().toImage(), original);
        }
        zoomOut();
        dialog.resize(490, 740);
        QCoreApplication::processEvents();
        QVERIFY(map->height() > map->width());
        checkOverview();
        capture(&dialog, "space-overview-tall");
    }

    void spacePixelMix()
    {
        for (double ratio : {0.8, 1.0, 2.0}) {
            SpacePixels pixels;
            pixels.reset({96, 64}, ratio);
            QImage image(QSize(96, 64) * ratio, QImage::Format_RGB32);
            image.setDevicePixelRatio(ratio);
            image.fill(Qt::black);
            // Split pixels on either side of an internal block boundary.
            for (int x : {31, 32}) {
                pixels.add(QRectF(x/ratio, 1/ratio, .25/ratio, 1/ratio), qRgb(200, 0, 0));
                for (int i = 0; i < 300; ++i)
                    pixels.add(QRectF((x + .25 + i/400.0)/ratio, 1/ratio, .0025/ratio, 1/ratio),
                               qRgb(0, 100, 240));
            }
            QPainter painter(&image);
            pixels.paint(painter);
            painter.end();
            QCOMPARE(image.pixelColor(31, 1), QColor(50, 75, 180));
            QCOMPARE(image.pixelColor(32, 1), QColor(50, 75, 180));
            QCOMPARE(image.pixelColor(33, 1), QColor(Qt::black));
        }
    }

    void spaceFolderLabels()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        const QString videos = "Videos - family recordings and edited travel footage from the summer holidays";
        const QString movie = "WWWW - a very long recording of the journey back home from the mountains - WWWW";
        for (const QString &folder : QStringList{"Archive/Documents", "Archive/Photos", "Music", videos}) {
            QVERIFY(root.mkpath(folder));
            QFile file(root.filePath(folder + "/" + (folder == videos ? movie : QStringLiteral("sample"))));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(QByteArray(65536, 'x')), 65536);
        }
        SpaceAnalyzer dialog(temp.path(), nullptr);
        dialog.show();
        auto *map = dialog.findChild<QWidget *>("spaceMap");
        QVERIFY(map);
        QTRY_VERIFY(map->isEnabled());
        // Archive fills the left half. Its two files occupy equal quarters.
        auto *labels = dialog.findChild<QCheckBox *>("spaceShowLabels");
        QVERIFY(labels && labels->isVisible() && labels->isChecked());
        const auto hasText = [&](QRect area, bool folder) {
            const auto image = map->grab(area).toImage();
            const bool checked = labels->isChecked();
            labels->setChecked(false);
            const auto base = map->grab(area).toImage();
            labels->setChecked(checked);
            bool background = false, text = false;
            for (int y = 0; y < image.height(); ++y)
                for (int x = 0; x < image.width(); ++x) {
                    const auto c = image.pixel(x, y);
                    const auto under = base.pixel(x, y);
                    // Compare the tint against the underlying file shading.
                    if (qRed(c) > qRed(under) + 10 && qBlue(c) < qBlue(under) - 10)
                        background |= folder ? qGreen(c) > qGreen(under) - 20
                                             : qGreen(c) < qGreen(under) - 30;
                    if (folder) {
                        text |= qGray(c) < 85;
                    } else {
                        text |= qRed(c) > 210 && qGreen(c) > 210 && qBlue(c) > 210;
                    }
                    if (background && text)
                        return true;
                }
            return false;
        };
        const int w = map->width() / 2, h = map->height() / 2;
        const QRect corner(4, 4, 120, map->fontMetrics().height() + 4);
        QVERIFY(hasText(corner, true));
        QVERIFY(hasText(corner.translated(w, 0), true));
        QVERIFY(hasText(corner.translated(0, h), true));
        const QRect center(w / 2 - 35, h / 2 - 12, 70, 24);
        QVERIFY(hasText(center, false));
        QVERIFY(hasText(center.translated(w, h), false));
        capture(&dialog, "space-labels");
        QTest::mouseClick(map, Qt::LeftButton, {}, QPoint(20, 20));
        QVERIFY(hasText(center, false));
        capture(&dialog, "space-labels-inside");
        auto *path = dialog.findChild<QLineEdit *>("spaceSelection");
        QVERIFY(path && !path->text().isEmpty());
        const auto selected = path->text();
        QWheelEvent zoom(QPoint(), map->mapToGlobal(QPoint()), {}, QPoint(0, 120),
                         Qt::NoButton, {}, Qt::NoScrollPhase, false);
        QApplication::sendEvent(map, &zoom);
        const auto before = map->grab().toImage();
        QTest::mouseClick(labels, Qt::LeftButton);
        QVERIFY(!labels->isChecked());
        QVERIFY(!hasText(corner, true));
        QVERIFY(map->grab().toImage() != before);
        QCOMPARE(path->text(), selected);
        capture(&dialog, "space-labels-hidden");
        QTest::mouseClick(labels, Qt::LeftButton);
        QCOMPARE(map->grab().toImage(), before);
        QTest::keyClick(map, Qt::Key_0);
        QTest::keyClick(map, Qt::Key_Backspace);
        dialog.resize(540, 430);
        QCoreApplication::processEvents();
        capture(&dialog, "space-labels-small");
        const int half = map->width() / 2;
        const int lower = map->height() / 2;
        QVERIFY(hasText(corner.translated(half, lower), true));
        QVERIFY(hasText(QRect(half, lower + lower / 2 - 12, half, 24), false));

        // Reserve the size suffix before checking the eight-character cutoff.
        const auto fm = map->fontMetrics();
        const auto checkWidth = [&](int pairs, bool visible) {
            const QString end(pairs, u'W');
            const int width = fm.horizontalAdvance(end + u'…' + end + " - 64 KB") + 18 + 2;
            const auto start = map->rect().center() - QPoint(half / 2, 0);
            const auto finish = start + QPoint(map->width() - half - width, 0);
            QTest::mousePress(map, Qt::LeftButton, {}, start);
            QTest::mouseMove(map, finish);
            QTest::mouseRelease(map, Qt::LeftButton, {}, finish);
            QCOMPARE(hasText(QRect(map->width() - width, lower + lower / 2 - 12, width, 24), false), visible);
            QTest::keyClick(map, Qt::Key_0);
        };
        checkWidth(4, true);
        checkWidth(3, false);
    }

    void spaceRendering()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkpath("Projects/Source/Assets/Images"));
        QVERIFY(root.mkdir("Cache"));
        const auto create = [&](const QString &path, int bytes) {
            QFile file(root.filePath(path));
            return file.open(QIODevice::WriteOnly) && file.write(QByteArray(bytes, 'x')) == bytes;
        };
        QVERIFY(create("Projects/Source/Assets/Images/large.png", 8 * 1024 * 1024));
        QVERIFY(create("Projects/Source/Assets/other.bin", 3 * 1024 * 1024));
        QVERIFY(create("Projects/Source/data.bin", 4 * 1024 * 1024));
        QVERIFY(create("Projects/archive.zip", 6 * 1024 * 1024));
        for (int i = 0; i < 2048; ++i)
            QVERIFY(create(QString("Cache/%1").arg(i), 2048 + i % 37));

        SpaceAnalyzer dialog(temp.path(), nullptr);
        dialog.show();
        auto *map = dialog.findChild<QWidget *>("spaceMap");
        auto *path = dialog.findChild<QLineEdit *>("spaceSelection");
        QVERIFY(map && path);
        QTRY_VERIFY(map->isEnabled());
        const auto gaps = [&] {
            const auto image = map->grab().toImage();
            int count = 0;
            for (int y = 1; y < image.height()-1; ++y)
                for (int x = 1; x < image.width()-1; ++x)
                    if (image.pixelColor(x, y) == QColor("#182637"))
                        ++count;
            return count;
        };
        capture(&dialog, "space-dense");
        QCOMPARE(gaps(), 0);
        const QPoint point(30, 55);
        const auto click = [&](const QString &name) {
            QTest::mouseClick(map, Qt::LeftButton, {}, point);
            QCOMPARE(QDir::fromNativeSeparators(path->text()), root.filePath(name));
            QCoreApplication::processEvents();
        };
        const auto outerEdge = [&] {
            const auto image = map->grab().toImage();
            int edge = -1;
            for (int y = image.height()/2; y < image.height()/2 + 30; ++y) {
                for (int x = image.width()-1; x > edge; --x) {
                    const auto c = image.pixelColor(x, y);
                    if (c.red() > c.green() && c.green() > 80 && c.blue() < 110)
                        edge = x;
                }
            }
            return edge;
        };
        click("Projects");
        const int edge = outerEdge();
        QVERIFY(edge > 0);
        capture(&dialog, "space-outer");
        click("Projects/Source");
        click("Projects/Source/Assets");
        click("Projects/Source/Assets/Images");
        capture(&dialog, "space-folder");
        click("Projects/Source/Assets/Images/large.png");
        QVERIFY(qAbs(outerEdge() - edge) <= 1);
        const auto drilled = map->grab().toImage();
        for (int i = 0; i < 5; ++i)
            QTest::keyClick(map, Qt::Key_Backspace);
        QVERIFY(path->text().isEmpty());
        QTest::mouseClick(map, Qt::LeftButton, Qt::AltModifier, point);
        QCOMPARE(QDir::fromNativeSeparators(path->text()), root.filePath("Projects/Source/Assets/Images/large.png"));
        QCOMPARE(map->grab().toImage(), drilled);
        capture(&dialog, "space-file");
        QWheelEvent wheel(QPoint(), map->mapToGlobal(QPoint()), {}, QPoint(0, 480),
                          Qt::NoButton, {}, Qt::NoScrollPhase, false);
        QApplication::sendEvent(map, &wheel);
        const auto zoomed = map->grab().toImage();
        QVERIFY(zoomed != drilled);
        capture(&dialog, "space-file-zoomed");
        const auto pan = [&](QPoint delta) {
            const auto start = map->rect().center();
            QTest::mousePress(map, Qt::LeftButton, {}, start);
            QTest::mouseMove(map, start + delta);
            QTest::mouseRelease(map, Qt::LeftButton, {}, start + delta);
        };
        pan({50, 50});
        QVERIFY(map->grab().toImage() != zoomed);
        pan({-100, -200});
        QVERIFY(!path->text().isEmpty());
        capture(&dialog, "space-label-offscreen");
        QTest::keyClick(map, Qt::Key_0);
        dialog.resize(480, 410);
        QCoreApplication::processEvents();
        capture(&dialog, "space-file-small");
        for (int i = 0; i < 5; ++i)
            QTest::keyClick(map, Qt::Key_Backspace);
        QCOMPARE(gaps(), 0);
    }

    void spaceTinyFile()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QFile large(temp.filePath("large"));
        QFile tiny(temp.filePath("tiny"));
        QVERIFY(large.open(QIODevice::WriteOnly));
        QCOMPARE(large.write(QByteArray(8 * 1024 * 1024, 'x')), 8 * 1024 * 1024);
        large.close();
        QVERIFY(tiny.open(QIODevice::WriteOnly));
        QCOMPARE(tiny.write(QByteArray(2048, 'x')), 2048);
        tiny.close();
        SpaceAnalyzer dialog(temp.path(), nullptr);
        dialog.show();
        QVERIFY(dialog.findChild<QProgressBar *>()->isVisible());
        auto *map = dialog.findChild<QWidget *>("spaceMap");
        QVERIFY(map);
        QTRY_VERIFY(map->isEnabled());
        const auto fit = map->grab().toImage();
        const auto zoom = [&](int steps) {
            const QPoint anchor(map->width() - 4, map->height()/2);
            QWheelEvent event(anchor, map->mapToGlobal(anchor), {}, QPoint(0, 120 * steps),
                              Qt::NoButton, {}, Qt::NoScrollPhase, false);
            QApplication::sendEvent(map, &event);
        };
        // Keep panning to the right edge where the one-block strip lives.
        for (int i = 0; i < 5; ++i) {
            zoom(8);
            const auto point = map->rect().center();
            QTest::mousePress(map, Qt::LeftButton, {}, point);
            QTest::mouseMove(map, point - QPoint(60, 0));
            QTest::mouseRelease(map, Qt::LeftButton, {}, point - QPoint(60, 0));
        }
        QTest::mouseClick(map, Qt::LeftButton, {}, map->rect().center());
        auto *selection = dialog.findChild<QLineEdit *>("spaceSelection");
        QVERIFY(selection);
        QCOMPARE(QDir::fromNativeSeparators(selection->text()), tiny.fileName());
        QCoreApplication::processEvents();
        capture(&dialog, "space-tiny");
        QTest::keyClick(map, Qt::Key_Backspace);
        QTest::keyClick(map, Qt::Key_0);
        QCOMPARE(map->grab().toImage(), fit);
    }

    void spaceAnalysis()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkpath("Music/Live"));
        QVERIFY(root.mkdir("Photos"));
        const auto write = [&](QString name, int bytes) {
            QFile f(root.filePath(name));
            if (!f.open(QIODevice::WriteOnly) || f.write(QByteArray(bytes, 'x')) != bytes || !f.flush())
                return false;
            const int days[] = {0, 1, 3, 12, 150, 500, 3800};
            return f.setFileTime(QDateTime::currentDateTime().addDays(-days[bytes % 7]), QFileDevice::FileModificationTime);
        };
        QVERIFY(write("Music/Live/show.wav", 100 * 4096));
        QVERIFY(write("Music/demo.wav", 50 * 4096));
        QVERIFY(write("notes.txt", 40 * 4096));
        for (int i = 0; i < 100; ++i)
            QVERIFY(write(QString("Photos/%1.jpg").arg(i), 2048 + i));
        SpaceTree tree;
        tree.scan(temp.path(), std::atomic_bool(false));
        QCOMPARE(tree.root.bytes, 290 * 4096);
        QCOMPARE(tree.errors, 0);
        tree.capacity = tree.root.bytes + 5550;
        tree.free = 4000;
        tree.volume = temp.path();
        QVERIFY(tree.wholeDrive());
        QCOMPARE(tree.unknown(), 1550);
        auto *photosFolder = tree.root.children.at(1).get();
        QSet<int> bands;
        QSet<quint32> shades;
        for (const auto &photo : photosFolder->children) {
            bands.insert(photo->ageBand);
            shades.insert(photo->shade);
        }
        QCOMPARE(shades.size(), 100);
        QVERIFY(bands.contains(0) && bands.contains(8));
        auto *music = tree.root.children.front().get();
        music->children.front()->markRemoved();
        QCOMPARE(tree.root.removedBytes, 100 * 4096);
        music->markRemoved();
        QCOMPARE(tree.root.removedBytes, 150 * 4096);
        QVERIFY(music->children.back()->gone());

        userSettings().setValue("panes/left", temp.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), temp.path());
        QAction *analyze = nullptr;
        for (auto *action : window.findChildren<QAction *>())
            if (action->text() == "Inspect used space...")
                analyze = action;
        QVERIFY(analyze && analyze->isEnabled());
        QCOMPARE(analyze->shortcut(), QKeySequence(Qt::ControlModifier | Qt::Key_I));
        QTest::keyClick(window.windowHandle(), Qt::Key_I, Qt::ControlModifier);
        auto *dialog = window.findChild<SpaceAnalyzer *>();
        QVERIFY(dialog);
        auto *map = dialog->findChild<QWidget *>("spaceMap");
        QVERIFY(map);
        QCOMPARE(dialog->windowTitle(), "Inspect used space");
        QTRY_VERIFY(map->hasFocus());
        auto *path = dialog->findChild<QLineEdit *>();
        QCOMPARE(QDir::fromNativeSeparators(path->text()), temp.path());
        const auto contains = [&](QString value) {
            for (auto *label : dialog->findChildren<QLabel *>())
                if (label->text().contains(value))
                    return true;
            return false;
        };
        QVERIFY(contains(formatByteCount(290 * 4096) + " bytes"));
        QVERIFY(contains("Total   "));
        QVERIFY(!dialog->findChild<QLabel *>("spaceZoom"));
        for (auto *label : dialog->findChildren<QLabel *>())
            QVERIFY(!label->text().startsWith("Modified"));
        for (auto *button : dialog->findChildren<QPushButton *>())
            QVERIFY(button->text() != "Fit");
        capture(dialog, "space-default");
        const auto tip = [&](QPoint point) {
            QHelpEvent event(QEvent::ToolTip, point, map->mapToGlobal(point));
            QApplication::sendEvent(map, &event);
            const auto text = QToolTip::text();
            QToolTip::hideText();
            return QDir::fromNativeSeparators(text);
        };
        const QPoint center(map->width()/4, map->height()/3);
        const auto show = root.filePath("Music/Live/show.wav");
        const auto tooltip = tip(center);
        QVERIFY(tooltip.contains(show));
        QVERIFY(tooltip.contains(formatByteCount(100 * 4096) + " bytes"));
        QVERIFY(tooltip.contains("Modified " + QFileInfo(show).lastModified().toString("yyyy-MM-dd HH:mm:ss")));
        QVERIFY(!tooltip.contains(" ago"));
        QVERIFY(tip({6, 6}).contains(root.filePath("Music/Live/show.wav")));
        auto *selection = dialog->findChild<QLineEdit *>("spaceSelection");
        QVERIFY(selection);
        const auto selected = [&] { return QDir::fromNativeSeparators(selection->text()); };
        const auto wheel = [&](QPoint point, int steps) {
            QWheelEvent event(point, map->mapToGlobal(point), {}, QPoint(0, 120 * steps),
                              Qt::NoButton, {}, Qt::NoScrollPhase, false);
            QApplication::sendEvent(map, &event);
        };
        const auto initial = map->grab().toImage();
        const QPoint photos(3*map->width()/4, map->height()/4);
        const auto photoTip = tip(photos);
        QVERIFY(photoTip.contains("Photos/"));
        wheel(photos, 4);
        QVERIFY(map->grab().toImage() != initial);
        QCOMPARE(tip(photos), photoTip);
        capture(dialog, "space-zoom");
        wheel(photos, -4);
        QCOMPARE(map->grab().toImage(), initial);
        wheel(photos, 4);
        const QPoint drag(-320, 160);
        const QPoint start(map->width()/2, map->height()/3);
        QTest::mousePress(map, Qt::LeftButton, {}, start);
        QTest::mouseMove(map, start + drag);
        QTest::mouseRelease(map, Qt::LeftButton, {}, start + drag);
        QVERIFY(selected().isEmpty());
        QCOMPARE(tip(photos + drag), photoTip);
        QVERIFY(tip(photos) != photoTip);
        wheel(photos, -4);
        QTest::keyClick(map, Qt::Key_0);
        QCOMPARE(map->grab().toImage(), initial);
        wheel(photos, 100);
        const auto maximum = map->grab().toImage();
        wheel(photos, 10);
        QCOMPARE(map->grab().toImage(), maximum);
        QTest::keyClick(map, Qt::Key_0);
        QCOMPARE(map->grab().toImage(), initial);
        QTest::mouseClick(map, Qt::LeftButton, {}, center);
        QCOMPARE(selected(), root.filePath("Music"));
        QTest::keyClick(map, Qt::Key_Right, Qt::ShiftModifier);
        QVERIFY(contains("1 marked"));
        QTest::keyClick(map, Qt::Key_Insert);
        QVERIFY(contains("2 marked"));
        QTimer cancelRemoval;
        QString previewPath, previewName;
        QString previewCapture = "space-preview-multiple";
        connect(&cancelRemoval, &QTimer::timeout, &cancelRemoval, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            if (!box)
                return;
            previewName = box->informativeText();
            previewPath = selected();
            capture(dialog, previewCapture);
            box->button(QMessageBox::Cancel)->click();
        });
        cancelRemoval.start(20);
        wheel(center, 8);
        QVERIFY(tip(photos) != photoTip);
        QTest::keyClick(map, Qt::Key_Delete);
        QCOMPARE(previewPath, temp.path());
        QVERIFY(tip(photos).contains("Photos/"));
        QVERIFY(contains("2 marked"));
        QTest::mouseClick(map, Qt::LeftButton, Qt::ControlModifier, center);
        QVERIFY(contains("1 marked"));
        QTest::mouseClick(map, Qt::LeftButton, {}, center);
        QCOMPARE(selected(), root.filePath("Music/Live"));
        QVERIFY(!contains("marked"));
        previewCapture = "space-preview-folder";
        QTest::keyClick(map, Qt::Key_Delete);
        QCOMPARE(previewName, "Live");
        QCOMPARE(previewPath, root.filePath("Music/Live"));
        QTest::mouseClick(map, Qt::LeftButton, {}, {center.x(), 5*map->height()/6});
        QCOMPARE(selected(), root.filePath("Music/demo.wav"));
        QTest::mouseClick(map, Qt::LeftButton, {}, center);
        QCOMPARE(selected(), root.filePath("Music/Live"));
        QTest::mouseClick(map, Qt::LeftButton, {}, center);
        QCOMPARE(selected(), root.filePath("Music/Live/show.wav"));
        capture(dialog, "space-chain");
        previewCapture = "space-preview-file";
        QTest::keyClick(map, Qt::Key_Delete, Qt::ShiftModifier);
        QCOMPARE(previewName, "show.wav");
        QCOMPARE(previewPath, root.filePath("Music/Live/show.wav"));
        QTest::keyClick(map, Qt::Key_Space);
        const auto popup = [&](QPoint pos) {
            QContextMenuEvent event(QContextMenuEvent::Mouse, pos, map->mapToGlobal(pos));
            QApplication::sendEvent(map, &event);
            return qobject_cast<QMenu *>(QApplication::activePopupWidget());
        };
        const auto reveal = [&](QPoint pos) {
            auto *menu = popup(pos);
            QVERIFY(menu);
            QCOMPARE(menu->actions().size(), 4);
            auto *action = menu->actions().first();
            QCOMPARE(action->text(), "Reveal in active pane");
            capture(menu, "space-reveal-menu");
            QTest::mouseClick(menu, Qt::LeftButton, {}, menu->actionGeometry(action).center());
            QTRY_VERIFY(window.isActiveWindow());
            QVERIFY(dialog->isVisible());
            QVERIFY(contains("1 marked"));
            QCOMPARE(QDir::fromNativeSeparators(path->text()), temp.path());
        };
        reveal(center);
        QTRY_VERIFY(view->hasFocus());
        QTRY_COMPARE(panel->currentItem().absoluteFilePath(), root.filePath("Music/Live/show.wav"));
        QVERIFY(panel->markedItems().isEmpty());
        capture(&window, "space-reveal-file");
        QTest::keyClick(view, Qt::Key_Tab);
        QTRY_VERIFY(!view->hasFocus());
        auto *otherView = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(otherView);
        auto *other = qobject_cast<FilePanel *>(otherView->parentWidget());
        QVERIFY(other && other != panel);
        dialog->raise();
        dialog->activateWindow();
        QTRY_VERIFY(map->hasFocus());
        QTest::keyClick(map, Qt::Key_Backspace);
        QTest::keyClick(map, Qt::Key_Backspace);
        QCOMPARE(selected(), root.filePath("Music"));
        QTest::keyClick(map, Qt::Key_Space);
        auto *fileMenu = popup(center);
        QVERIFY(fileMenu);
        auto *trash = fileMenu->actions().at(2);
        QCOMPARE(trash->text(), "Move file to trash…");
        previewCapture = "space-preview-context";
        QTest::mouseClick(fileMenu, Qt::LeftButton, {}, fileMenu->actionGeometry(trash).center());
        cancelRemoval.stop();
        QCOMPARE(previewName, "show.wav");
        QCOMPARE(previewPath, root.filePath("Music/Live/show.wav"));
        QCOMPARE(selected(), root.filePath("Music"));
        QVERIFY(contains("1 marked"));
        reveal({6, 6});
        QTRY_VERIFY(otherView->hasFocus());
        QTRY_COMPARE(other->currentItem().absoluteFilePath(), root.filePath("Music"));
        QVERIFY(other->markedItems().isEmpty());
        QCOMPARE(panel->currentItem().absoluteFilePath(), root.filePath("Music/Live/show.wav"));
        capture(&window, "space-reveal-folder");
        // Leave the watched folder before the deletion checks below.
        panel->revealFile(QFileInfo(root.filePath("Music")));
        QTRY_COMPARE(panel->currentItem().absoluteFilePath(), root.filePath("Music"));
        dialog->raise();
        dialog->activateWindow();
        QTRY_VERIFY(map->hasFocus());
        QVERIFY(write("Music/new.wav", 123456));
        QTest::mouseClick(map, Qt::LeftButton, {}, center);
        QCOMPARE(selected(), root.filePath("Music/Live"));
        QVERIFY(contains(formatByteCount(290 * 4096) + " bytes"));
        QTest::keyClick(map, Qt::Key_Insert);
        QVERIFY(contains("1 marked"));

        QTimer poll;
        int prompts = 0;
        connect(&poll, &QTimer::timeout, &poll, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                ++prompts;
                box->button(prompts <= 2 ? QMessageBox::Cancel : QMessageBox::Yes)->click();
            }
        });
        poll.start(20);
        QTest::keyClick(map, Qt::Key_F8);
        QTest::keyClick(map, Qt::Key_Delete);
        QCOMPARE(prompts, 2);
        QVERIFY(root.exists("Music/Live/show.wav"));
        QTest::keyClick(map, Qt::Key_Delete, Qt::ShiftModifier);
        poll.stop();
        QCOMPARE(prompts, 4);
        QTRY_VERIFY(!root.exists("Music/Live"));
        QTRY_VERIFY(contains(formatByteCount(190 * 4096) + " bytes"));
        QTRY_VERIFY(map->hasFocus());
        QVERIFY(root.exists("Music/demo.wav"));
        QVERIFY(root.exists("Music/new.wav"));
        QTest::keyClick(map, Qt::Key_Backspace);
        QTRY_VERIFY(contains(formatByteCount(190 * 4096) + " bytes"));
        QVERIFY(tip(center).contains("Removed"));
        QVERIFY(!popup(center));
        dialog->resize(650, 440);
        QCoreApplication::processEvents();
        capture(dialog, "space-removed");
        const QPoint demo(2*map->width()/5, 5*map->height()/6);
        QVERIFY(tip(demo).contains("demo.wav"));
        auto *removeMenu = popup(demo);
        QVERIFY(removeMenu);
        auto *permanent = removeMenu->actions().last();
        QCOMPARE(permanent->text(), "Permanently delete file…");
        poll.start(20);
        QTest::mouseClick(removeMenu, Qt::LeftButton, {}, removeMenu->actionGeometry(permanent).center());
        poll.stop();
        QCOMPARE(prompts, 5);
        QTRY_VERIFY(!root.exists("Music/demo.wav"));
        QTRY_VERIFY(contains(formatByteCount(140 * 4096) + " bytes"));
        QVERIFY(root.exists("Music/new.wav"));
        dialog->close();
    }


    void deleteShortcut()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QFile file(temp.filePath("keep.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        userSettings().setValue("panes/left", temp.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), temp.path());
        panel->focusCreatedFolder(temp.path(), "keep.txt");
        QTRY_COMPARE(panel->currentItem().fileName(), "keep.txt");

        QString title;
        QTimer poll;
        connect(&poll, &QTimer::timeout, &poll, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            title = dialog->windowTitle();
            if (auto *tree = dialog->findChild<QTreeWidget *>()) {
                const auto inspect = tree->findItems("Ctrl+I", Qt::MatchExactly);
                const auto scan = tree->findItems("Ctrl+.", Qt::MatchExactly);
                if (scan.size() != 1 || !scan.first()->text(1).contains("Scan folder sizes"))
                    title.clear();
                if (inspect.size() == 1 && inspect.first()->text(1).contains("Inspect used space"))
                    capture(dialog, "space-shortcut");
                else
                    title.clear();
                const auto rows = tree->findItems("F8 / Delete", Qt::MatchExactly);
                if (!rows.isEmpty())
                    tree->scrollToItem(rows.first(), QAbstractItemView::PositionAtCenter);
                else
                    title.clear();
                capture(dialog, "delete-help");
            } else {
                capture(dialog, "delete-confirmation");
            }
            dialog->reject();
        });
        poll.start(20);
        QTest::keyClick(view, Qt::Key_F1);
        QCOMPARE(title, "Keyboard shortcuts");
        for (auto key : {Qt::Key_F8, Qt::Key_Delete}) {
            QTRY_VERIFY(view->hasFocus());
            title.clear();
            QTest::keyClick(view, key);
            QCOMPARE(title, QFile::supportsMoveToTrash() ? QString("Move to trash") : QString());
            QVERIFY(file.exists());
        }
        QTRY_VERIFY(view->hasFocus());
        QTest::keyClick(view, Qt::Key_Delete, Qt::ShiftModifier);
        QCOMPARE(title, "Permanently delete");
        QVERIFY(file.exists());
        QTRY_VERIFY(view->hasFocus());
        QTest::keyClick(view, Qt::Key_F6, Qt::ShiftModifier);
        QTRY_VERIFY(qobject_cast<QLineEdit *>(QApplication::focusWidget()));
        auto *editor = qobject_cast<QLineEdit *>(QApplication::focusWidget());
        editor->setCursorPosition(0);
        QTest::keyClick(editor, Qt::Key_Delete);
        QCOMPARE(editor->text(), "eep.txt");
        QTest::keyClick(window.windowHandle(), Qt::Key_Escape);
        QVERIFY(file.exists());
        window.close();
        userSettings().clear();
    }

    void lineEditArrows()
    {
        CommandLine line;
        auto *edit = line.findChild<QLineEdit *>();
        QVERIFY(edit);
        edit->setText("one two three");
        for (bool backwards : {false, true}) {
            for (auto key : {Qt::Key_Left, Qt::Key_Right}) {
                edit->setSelection(backwards ? 7 : 4, backwards ? -3 : 3);
                QTest::keyClick(edit, key);
                QVERIFY(!edit->hasSelectedText());
                QCOMPARE(edit->cursorPosition(), key == Qt::Key_Left ? 4 : 7);
                QTest::keyClick(edit, key);
                QCOMPARE(edit->cursorPosition(), key == Qt::Key_Left ? 3 : 8);
            }
        }
        edit->setSelection(4, 3);
        QTest::keyClick(edit, Qt::Key_Left, Qt::ShiftModifier);
        QCOMPARE(edit->selectedText(), QString("tw"));
        QCOMPARE(edit->text(), QString("one two three"));
    }

    void renameCursor()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        for (int i = 100; i < 200; ++i) {
            QVERIFY(root.mkdir(QString::number(i)));
            QVERIFY(QFile(root.filePath(QString::number(i) + ".txt")).open(QIODevice::WriteOnly));
        }
        userSettings().setValue("panes/left", root.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), root.path());
        for (const auto &suffix : QStringList{"", ".txt"}) {
            const QString before = "130" + suffix;
            const QString after = "170a" + suffix;
            panel->focusCreatedFolder(root.path(), before);
            QTRY_COMPARE(panel->currentItem().fileName(), before);
            view->scrollTo(view->currentIndex(), QAbstractItemView::PositionAtCenter);
            const int top = view->visualRect(view->currentIndex()).top();
            QTest::keyClick(view, Qt::Key_F6, Qt::ShiftModifier);
            QTRY_VERIFY(qobject_cast<QLineEdit *>(QApplication::focusWidget()));
            auto *initial = qobject_cast<QLineEdit *>(QApplication::focusWidget());
            QCOMPARE(initial->selectedText(), QString("130"));
            QTRY_COMPARE(initial->geometry().right() + 1, view->columnViewportPosition(2));
            if (!suffix.isEmpty()) {
                capture(&window, "rename-span");
                window.resize(880, 540);
                view->setColumnWidth(0, 160);
                view->setColumnWidth(1, 90);
                QTRY_COMPARE(initial->geometry().right() + 1, view->columnViewportPosition(2));
                capture(&window, "rename-span-small");
            }
            QTest::keyClick(window.windowHandle(), Qt::Key_Left);
            QVERIFY(!initial->hasSelectedText());
            QCOMPARE(initial->cursorPosition(), 0);
            // The inline editor can be destroyed before a delayed key release.
            QTest::keyClick(window.windowHandle(), Qt::Key_Escape);
            QTRY_VERIFY(view->hasFocus());
            QTRY_COMPARE(panel->currentItem().fileName(), before);
            QTest::keyClick(view, Qt::Key_F6, Qt::ShiftModifier);
            QTRY_VERIFY(qobject_cast<QLineEdit *>(QApplication::focusWidget()));
            auto *editor = qobject_cast<QLineEdit *>(QApplication::focusWidget());
            QCOMPARE(editor->selectedText(), QString("130"));
            QTest::keyClick(window.windowHandle(), Qt::Key_Right);
            QVERIFY(!editor->hasSelectedText());
            QCOMPARE(editor->cursorPosition(), 3);
            QCOMPARE(editor->text(), before);
            if (!suffix.isEmpty())
                capture(&window, "rename-selection-end");
            editor->setText(after);
            QTest::keyClick(window.windowHandle(), Qt::Key_Return);
            QTRY_COMPARE(panel->currentItem().fileName(), after);
            QVERIFY(root.exists(after));
            QVERIFY(!root.exists(before));
            QTRY_COMPARE(view->visualRect(view->currentIndex()).top(), top);
            capture(&window, suffix.isEmpty() ? "rename-folder" : "rename-file");
        }
        window.close();
        userSettings().clear();
    }

    void byteColors()
    {
        for (const QColor &background : {QColor(Qt::white), QColor("#202020")}) {
            const auto ranges = byteFormats(u"≥12 345 678 901 234 (56 789)", background);
            QCOMPARE(ranges.size(), 7);
            const auto color = [&](int i) { return ranges.at(i).format.foreground().color(); };
            QCOMPARE(ranges.first().start, 1);
            QCOMPARE(ranges.first().length, 2);
            QCOMPARE(color(0), color(1));
            QVERIFY(color(1).red() > color(1).green() && color(1).green() > color(1).blue());
            QVERIFY(color(2).red() > color(2).green() && color(2).green() == color(2).blue());
            QVERIFY(color(3).lightness() > color(4).lightness());
            QCOMPARE(color(3), color(5));
            QCOMPARE(color(4), color(6));
            QCOMPARE(color(4), background == Qt::white ? QColor("#5c5c5c") : QColor("#b3b3b3"));
        }
        QVERIFY(byteFormats(u"<DIR>", Qt::white).isEmpty());
    }

#ifdef Q_OS_LINUX
    void byteColorDisplay()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QVERIFY(QDir(temp.path()).mkdir("folder"));
        for (const auto &name : {"program", "folder/archive", "other"}) {
            QFile file(temp.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.resize(1234567890));
            QVERIFY(file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        }
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", temp.path());
        userSettings().remove("window/size");
        const QPalette original = QApplication::palette();
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), temp.path());
        panel->focusCreatedFolder(temp.path(), "program");
        QTRY_COMPARE(panel->currentItem().fileName(), "program");
        const auto sizeFont = view->currentIndex().siblingAtColumn(2).data(Qt::FontRole).value<QFont>();
        QCOMPARE(sizeFont.family(), AppFonts::preview().family());
        QTest::keyClick(view, Qt::Key_Space);
        auto *label = panel->findChild<QLabel *>("paneTotals");
        QTRY_VERIFY(label->text().endsWith("Bytes 1 234 567 890 / 2 469 135 780"));
        panel->focusCreatedFolder(temp.path(), "folder");
        QTRY_COMPARE(panel->currentItem().fileName(), "folder");
        QTest::keyClick(view, Qt::Key_Space);
        QTRY_VERIFY(label->text().endsWith("Bytes 2 469 135 780 / 3 703 703 670"));
        QTest::keyClick(view, Qt::Key_Q, Qt::ControlModifier);
        auto *preview = window.findChild<QPlainTextEdit *>();
        QVERIFY(preview);
        QTRY_COMPARE(preview->extraSelections().size(), 4);
        for (const bool dark : {false, true}) {
            QPalette palette = original;
            for (auto role : {QPalette::Window, QPalette::Base, QPalette::Button})
                palette.setColor(role, dark ? QColor("#202020") : QColor(Qt::white));
            for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
                palette.setColor(role, dark ? QColor(Qt::white) : QColor(Qt::black));
            window.setPalette(palette);
            view->setPalette(palette);
            view->viewport()->setPalette(palette);
            label->setPalette(palette);
            preview->setPalette(palette);
            preview->viewport()->setPalette(palette);
            for (auto *path : preview->parentWidget()->findChildren<QLabel *>())
                path->setPalette(palette);
            const auto expected = byteFormats(u"1 234 567 890", preview->palette().color(QPalette::Base));
            const auto selections = preview->extraSelections();
            QCOMPARE(selections.size(), expected.size());
            for (int i = 0; i < selections.size(); ++i)
                QCOMPARE(selections[i].format.foreground(), expected[i].format.foreground());
            const QString name = dark ? "bytes-dark" : "bytes-light";
            window.resize(1100, 640);
            QTRY_VERIFY(!view->horizontalScrollBar()->isVisible());
            capture(&window, name);
            window.resize(1350, 720);
            QTRY_VERIFY(!view->horizontalScrollBar()->isVisible());
            capture(&window, name + "-wide");
        }
        window.close();
        userSettings().clear();
    }
#endif

    void directoryWatch()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir folder(temp.filePath("incoming"));
        QVERIFY(QDir().mkdir(folder.path()));
        QFile download(folder.filePath("download.bin"));
        QVERIFY(download.open(QIODevice::WriteOnly));
        QCOMPARE(download.write("a"), 1);
        QVERIFY(download.flush());
        QFile anchor(folder.filePath("anchor.txt"));
        QVERIFY(anchor.open(QIODevice::WriteOnly));
        QCOMPARE(anchor.write("stay"), 4);
        anchor.close();

        userSettings().setValue("panes/left", folder.path());
        userSettings().setValue("panes/right", temp.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        auto *totals = panel->findChild<QLabel *>("paneTotals");
        QTRY_COMPARE(panel->directory(), folder.path());
        panel->sortFiles(FilePanel::SortColumn::Size);
        panel->focusCreatedFolder(folder.path(), "download.bin");
        QTRY_COMPARE(panel->currentItem().fileName(), "download.bin");
        QTest::keyClick(view, Qt::Key_Space);
        panel->focusCreatedFolder(folder.path(), "anchor.txt");
        QTRY_COMPARE(totals->text(), "Files 1/2    Folders 0/0    Bytes 1 / 5");
        QCOMPARE(download.write("bcdef"), 5);
        QVERIFY(download.flush());
        QTRY_COMPARE(totals->text(), "Files 1/2    Folders 0/0    Bytes 6 / 10");
        QCOMPARE(panel->currentItem().fileName(), "anchor.txt");
        QCOMPARE(panel->markedItems().first().fileName(), "download.bin");
        QCOMPARE(view->model()->index(1, 2, view->rootIndex()).data().toString(), "6");
        QCOMPARE(download.write("gh"), 2);
        QVERIFY(download.flush());
        QTRY_COMPARE(totals->text(), "Files 1/2    Folders 0/0    Bytes 8 / 12");
        capture(&window, "growth");
        download.close();

        // Replace the directory in one burst, retaining both names.
        QVERIFY(folder.removeRecursively());
        QVERIFY(QDir().mkdir(folder.path()));
        QVERIFY(anchor.open(QIODevice::WriteOnly));
        anchor.close();
        QVERIFY(download.open(QIODevice::WriteOnly));
        QCOMPARE(download.write("new"), 3);
        download.close();
        QTRY_COMPARE(totals->text(), "Files 1/2    Folders 0/0    Bytes 3 / 3");
        QCOMPARE(panel->currentItem().fileName(), "anchor.txt");

        QVERIFY(folder.removeRecursively());
        QTRY_COMPARE(totals->text(), "Files 0/0    Folders 0/0    Bytes 0 / 0");
        QVERIFY(panel->markedItems().isEmpty());
        QVERIFY(QDir().mkdir(folder.path()));
        QVERIFY(anchor.open(QIODevice::WriteOnly));
        anchor.close();
        QVERIFY(download.open(QIODevice::WriteOnly));
        download.close();
        QTRY_COMPARE(totals->text(), "Files 1/2    Folders 0/0    Bytes 0 / 0");
        QCOMPARE(panel->currentItem().fileName(), "anchor.txt");
        QCOMPARE(panel->markedItems().first().fileName(), "download.bin");

        QVERIFY(folder.removeRecursively());
        QTRY_COMPARE(totals->text(), "Files 0/0    Folders 0/0    Bytes 0 / 0");
        QVERIFY(QDir().mkdir(folder.path()));
        QFile replacement(folder.filePath("replacement.txt"));
        QVERIFY(replacement.open(QIODevice::WriteOnly));
        QCOMPARE(replacement.write("new"), 3);
        QVERIFY(replacement.flush());
        QTRY_COMPARE(totals->text(), "Files 0/1    Folders 0/0    Bytes 0 / 3");
        QCOMPARE(replacement.write("!"), 1);
        QVERIFY(replacement.flush());
        QTRY_COMPARE(totals->text(), "Files 0/1    Folders 0/0    Bytes 0 / 4");
        QCOMPARE(panel->directory(), folder.path());
        capture(&window, "recreated");
    }

#ifdef Q_OS_LINUX
    void movedAncestor()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString path = temp.filePath("1/2");
        QVERIFY(QDir(temp.path()).mkpath("1/2/3"));
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", path);
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *active = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(active);
        auto panels = window.findChildren<FilePanel *>();
        auto *source = qobject_cast<FilePanel *>(active->parentWidget());
        QVERIFY(panels.removeOne(source));
        QCOMPARE(panels.size(), 1);
        auto *other = panels.first();
        QTRY_COMPARE(source->directory(), temp.path());
        QTRY_COMPARE(other->directory(), path);
        auto *view = other->findChild<QTreeView *>();
        QVERIFY(view);
        const auto row = [view] { return view->model()->index(1, 0, view->rootIndex()).data().toString(); };
        QTRY_COMPARE(row(), "[3]");
        // A same-volume move to trash relocates the entire tree without
        // changing any entries in the watched directory.
        QVERIFY(QDir(temp.path()).rename("1", "trashed"));
        QVERIFY(QDir(temp.filePath("trashed/2/3")).exists());
        QTRY_COMPARE_WITH_TIMEOUT(row(), "<folder is missing>", 1500);
        capture(&window, "moved-ancestor");
        QTRY_COMPARE(other->directory(), temp.path());
        QCOMPARE(source->directory(), temp.path());
        QCOMPARE(QApplication::focusWidget(), active);
    }
#endif

    void missingFolder()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString path = temp.filePath("removed/child");
        QVERIFY(QDir().mkpath(path));
        QFile file(path + "/old.txt");
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        userSettings().setValue("panes/left", path);
        userSettings().setValue("panes/right", path);
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *active = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(active);
        auto panels = window.findChildren<FilePanel *>();
        QVERIFY(panels.removeOne(active));
        QCOMPARE(panels.size(), 1);
        auto *other = panels.first();
        QTRY_COMPARE(active->directory(), path);
        QTRY_COMPARE(other->directory(), path);
        QElapsedTimer elapsed;
        elapsed.start();
        QVERIFY(QDir(temp.filePath("removed")).removeRecursively());
        const auto status = [view] { return view->model()->index(1, 0, view->rootIndex()); };
        QTRY_COMPARE(status().data().toString(), "<folder is missing>");
        QCOMPARE(view->model()->rowCount(view->rootIndex()), 2);
        QVERIFY(!(status().flags() & Qt::ItemIsSelectable));
        QCOMPARE(view->currentIndex().data().toString(), "[..]");
        QTRY_COMPARE(other->findChild<QLabel *>("paneTotals")->text(), "Files 0/0    Folders 0/0    Bytes 0 / 0");
        capture(&window, "missing-folder");
        QTest::keyClick(view, Qt::Key_Return);
        QTRY_COMPARE_WITH_TIMEOUT(active->directory(), temp.path(), 1000);
        QCOMPARE(other->directory(), path);
        other->refresh();
        QTRY_COMPARE(other->directory(), temp.path());
        QVERIFY(elapsed.elapsed() >= 3000);
        QCOMPARE(QApplication::focusWidget(), view);
    }

    void paneTotals()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkdir("Documents"));
        QVERIFY(root.mkdir("Empty"));
        QFile file(root.filePath("report.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(QByteArray(1234, 'a')), 1234);
        file.close();
        QFile nested(root.filePath("Documents/nested.txt"));
        QVERIFY(nested.open(QIODevice::WriteOnly));
        QCOMPARE(nested.write("hello"), 5);
        nested.close();
        userSettings().setValue("panes/left", root.path());
        userSettings().setValue("panes/right", root.filePath("Empty"));
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        auto *label = panel->findChild<QLabel *>("paneTotals");
        QVERIFY(label);
        const auto labels = window.findChildren<QLabel *>("paneTotals");
        QCOMPARE(labels.size(), 2);
        auto *other = labels.first() == label ? labels.last() : labels.first();
        QTRY_COMPARE(panel->directory(), root.path());
        QTRY_COMPARE(label->text(), "Files 0/1    Folders 0/2    Bytes 0 / 1 234");
        QTRY_COMPARE(other->text(), "Files 0/0    Folders 0/0    Bytes 0 / 0");
        QCoreApplication::processEvents();
        capture(&window, "totals");
        panel->focusCreatedFolder(root.path(), "report.txt");
        QTRY_COMPARE(panel->currentItem().fileName(), "report.txt");
        const auto sizeFont = view->currentIndex().siblingAtColumn(2).data(Qt::FontRole).value<QFont>();
        QCOMPARE(sizeFont.family(), AppFonts::preview().family());
        QCOMPARE(view->currentIndex().siblingAtColumn(3).data(Qt::FontRole).value<QFont>(), sizeFont);
        QTest::keyClick(view, Qt::Key_Space);
        QCOMPARE(label->text(), "Files 1/1    Folders 0/2    Bytes 1 234 / 1 234");
        panel->focusCreatedFolder(root.path(), "Documents");
        QTRY_COMPARE(panel->currentItem().fileName(), "Documents");
        QTest::keyClick(view, Qt::Key_Space);
        QTRY_COMPARE(label->text(), "Files 1/1    Folders 1/2    Bytes 1 239 / 1 239");
        window.resize(880, 540);
        capture(&window, "totals-small");
        view->selectionModel()->clearSelection();
        QCOMPARE(label->text(), "Files 0/1    Folders 0/2    Bytes 0 / 1 239");
        QVERIFY(file.remove());
        QTRY_COMPARE(label->text(), "Files 0/0    Folders 0/2    Bytes 0 / 5");
        QCOMPARE(other->text(), "Files 0/0    Folders 0/0    Bytes 0 / 0");
        window.close();
        userSettings().clear();
    }

#ifdef Q_OS_LINUX
    void linuxClipboard()
    {
        QTemporaryDir source, destination;
        QVERIFY(source.isValid() && destination.isValid());
        const QString first = QStringLiteral("a #1.txt");
        const QString second = QStringLiteral("two ü.txt");
        for (const auto &name : {first, second})
            QVERIFY(QFile(source.filePath(name)).open(QIODevice::WriteOnly));
        userSettings().setValue("panes/left", source.path());
        userSettings().setValue("panes/right", destination.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 3);
        QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
        QTest::keyClick(view, Qt::Key_C, Qt::ControlModifier);
        auto *clipboard = QApplication::clipboard();
        const auto *data = clipboard->mimeData();
        QVERIFY(data && data->hasFormat("text/uri-list"));
        const auto a = QUrl::fromLocalFile(source.filePath(first));
        const auto b = QUrl::fromLocalFile(source.filePath(second));
        QCOMPARE(data->urls().size(), 2);
        QVERIFY(data->urls().contains(a) && data->urls().contains(b));
        const auto gnome = QStringLiteral("x-special/gnome-copied-files");
        const auto lines = data->data(gnome).split('\n');
        QCOMPARE(lines.first(), "copy");
        QVERIFY(lines.contains(a.toEncoded()) && lines.contains(b.toEncoded()));
        capture(&window, "clipboard");
        QTest::keyClick(view, Qt::Key_Tab);
        auto *target = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(target && target != view);
        QTRY_COMPARE(target->model()->rowCount(target->rootIndex()), 1);
        auto *standard = new QMimeData;
        standard->setUrls({a, QUrl("https://example.org/ignored")});
        clipboard->setMimeData(standard);
        QTest::keyClick(target, Qt::Key_V, Qt::ControlModifier);
        QTRY_VERIFY(QFileInfo::exists(destination.filePath(first)));
        auto *external = new QMimeData;
        external->setData(gnome, "cut\n" + b.toEncoded());
        clipboard->setMimeData(external);
        QTest::keyClick(target, Qt::Key_V, Qt::ControlModifier);
        QTRY_VERIFY(QFileInfo::exists(destination.filePath(second)));
        QVERIFY(QFileInfo::exists(source.filePath(second)));
        auto *input = window.findChild<CommandLine *>()->findChild<QLineEdit *>();
        input->setFocus();
        clipboard->setText("echo");
        QTest::keyClick(input, Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(input->text(), "echo");
        clipboard->clear();
    }
#endif

    void wildcardSelection()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkdir("Match folder"));
        QVERIFY(root.mkdir("Other folder"));
        for (const QString name : {"match.txt", "other.txt"}) {
            QFile file(root.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        userSettings().setValue("panes/left", root.path());
        userSettings().setValue("panes/right", root.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 5);
        const auto marked = [&] {
            QSet<QString> names;
            for (const auto &item : panel->markedItems())
                names.insert(item.fileName());
            return names;
        };
        QVERIFY(applyMask(view, Qt::Key_Plus, "MATCH*"));
        QCOMPARE(marked(), (QSet<QString>{"Match folder", "match.txt"}));
        QTRY_VERIFY(window.isActiveWindow());
        capture(&window, "wildcard-marks");
        QTest::keyClick(view, Qt::Key_Asterisk, Qt::KeypadModifier);
        QCOMPARE(marked(), (QSet<QString>{"Match folder", "other.txt"}));
        QVERIFY(applyMask(view, Qt::Key_Plus, "*"));
        QCOMPARE(marked(), (QSet<QString>{"Match folder", "Other folder", "match.txt", "other.txt"}));
        QCOMPARE(view->selectionModel()->selectedRows().size(), 4);
        QTRY_VERIFY(window.isActiveWindow());
        QVERIFY(applyMask(view, Qt::Key_Minus, "match*"));
        QCOMPARE(marked(), (QSet<QString>{"Other folder", "other.txt"}));
        QTRY_VERIFY(window.isActiveWindow());
        QVERIFY(applyMask(view, Qt::Key_Minus, "*", false));
        QCOMPARE(marked(), (QSet<QString>{"Other folder", "other.txt"}));
        QTRY_VERIFY(window.isActiveWindow());
        QVERIFY(applyMask(view, Qt::Key_Minus, "*"));
        QVERIFY(marked().isEmpty());
        capture(&window, "wildcard-marks-cleared");
    }

    void compareTextFiles()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFileInfoList files;
        for (int i = 0; i < 5; ++i) {
            QFile file(dir.filePath(QString("version-%1.txt").arg(i + 1)));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("Project settings\n");
            if (i > 0)
                file.write("theme = light\n");
            file.write("language = en\n\n");
            file.write(i == 2 ? "timeout = 60\n" : "timeout = 30\n");
            for (int j = 0; j < 55; ++j)
                file.write(QString("entry %1\n").arg(j).toUtf8());
            if (i == 0)
                file.write("end\n");
            files.append(QFileInfo(file));
        }
        QVERIFY(!canCompareFiles({files.first()}));
        QVERIFY(canCompareFiles(files.mid(0, 2)));
        QVERIFY(canCompareFiles(files));
        QVERIFY(!canCompareFiles(files + files));
        QVERIFY(!canCompareFiles({files.first(), QFileInfo(dir.path())}));

        userSettings().setValue("panes/left", dir.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        QAction *action = nullptr;
        for (auto *candidate : window.findChildren<QAction *>())
            if (candidate->text() == "Compare files...")
                action = candidate;
        QVERIFY(action);
        QVERIFY(!action->isEnabled());
        QTRY_VERIFY(view->model()->rowCount(view->rootIndex()) >= 5);
        view->selectAll();
        QTRY_VERIFY(action->isEnabled());

        bool checked = false;
        QTimer poll;
        connect(&poll, &QTimer::timeout, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog || dialog->windowTitle() != "Compare files")
                return;
            poll.stop();
            const auto close = qScopeGuard([&] { dialog->reject(); });
            auto *table = dialog->findChild<QTableView *>();
            QVERIFY(table);
            QCOMPARE(table->font().family(), AppFonts::preview().family());
            QCOMPARE(table->font().pointSizeF(), QFontDatabase::systemFont(QFontDatabase::FixedFont).pointSizeF());
            auto *model = table->model();
            QCOMPARE(model->columnCount(), 5);
            QCOMPARE(model->rowCount(), 61);
            for (int c = 0; c < 5; ++c) {
                const bool first = model->headerData(c, Qt::Horizontal).toString() == "version-1.txt";
                QCOMPARE(model->index(1, c).data().toString().isEmpty(), first);
                QVERIFY(model->index(2, c).data().toString().endsWith("language = en"));
                QVERIFY(!model->index(3, c).data().toString().isEmpty());
                QVERIFY(!model->index(2, c).data(Qt::BackgroundRole).isValid());
                QVERIFY(model->index(4, c).data(Qt::BackgroundRole).isValid());
            }
            auto buttons = dialog->findChildren<QPushButton *>();
            QCOMPARE(buttons.size(), 2);
            auto *prev = buttons[0], *next = buttons[1];
            QCOMPARE(table->currentIndex().row(), 1);
            QVERIFY(!prev->isEnabled());
            next->click();
            QCOMPARE(table->currentIndex().row(), 4);
            capture(dialog, "compare");
            dialog->resize(810, 460);
            QTest::qWait(40);
            capture(dialog, "compare-small");
            next->click();
            QCOMPARE(table->currentIndex().row(), 60);
            QVERIFY(table->visualRect(model->index(60, 0)).intersects(table->viewport()->rect()));
            QVERIFY(!next->isEnabled());
            prev->click();
            QCOMPARE(table->currentIndex().row(), 4);
            checked = true;
        });
        poll.start(40);
        action->trigger();
        QTRY_VERIFY(checked);
    }

    void comparePair_data()
    {
        QTest::addColumn<QByteArray>("left");
        QTest::addColumn<QByteArray>("right");
        QTest::addColumn<int>("firstChange");
        QTest::newRow("empty") << QByteArray() << QByteArray() << -1;
        QTest::newRow("line endings") << QByteArray("a\r\n") << QByteArray("a\n") << -1;
        QTest::newRow("missing newline") << QByteArray("a\nb") << QByteArray("a\nb\n") << 1;
        QTest::newRow("blank line") << QByteArray() << QByteArray("\n") << 0;
        QTest::newRow("binary") << QByteArray(1, '\0') << QByteArray("a") << -2;
    }

    void comparePair()
    {
        QFETCH(QByteArray, left);
        QFETCH(QByteArray, right);
        QFETCH(int, firstChange);
        QTemporaryDir dir;
        QFileInfoList files;
        for (const auto &bytes : {left, right}) {
            QFile file(dir.filePath(QString::number(files.size())));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(bytes), bytes.size());
            files.append(QFileInfo(file));
        }
        QWidget owner;
        QTimer poll;
        bool done = false;
        connect(&poll, &QTimer::timeout, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog || dialog->windowTitle() != "Compare files")
                return;
            poll.stop();
            const auto close = qScopeGuard([&] { dialog->reject(); });
            if (firstChange == -2) {
                QVERIFY(qobject_cast<QMessageBox *>(dialog));
            } else {
                auto *table = dialog->findChild<QTableView *>();
                QVERIFY(table);
                if (firstChange == -1) {
                    for (auto *button : dialog->findChildren<QPushButton *>())
                        QVERIFY(!button->isEnabled());
                    QVERIFY(dialog->findChild<QLabel *>()->text().contains("identical"));
                } else {
                    QCOMPARE(table->currentIndex().row(), firstChange);
                }
            }
            done = true;
        });
        poll.start(30);
        compareFiles(&owner, files);
        QTRY_VERIFY(done);
    }

    void searchList()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        for (const QString sub : {"docs", "docs/notes", "out"})
            QVERIFY(root.mkpath(sub));
        for (const QString name : {"docs/report.txt", "docs/notes/report.txt", "docs/notes/second.txt"}) {
            QFile file(root.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(name.endsWith("second.txt") ? "\xC3\x84" "bcd" : "\xC3\xA4" "bcd"), 5);
        }
        userSettings().setValue("panes/left", root.filePath("docs"));
        userSettings().setValue("panes/right", root.filePath("out"));
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), root.filePath("docs"));
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 3);
        QTest::keyClick(view, Qt::Key_End);
        QCOMPARE(panel->currentItem().fileName(), QString("report.txt"));
        QVERIFY(panel->markedItems().isEmpty());
        QTest::keyClick(view, Qt::Key_Space);
        QTest::keyClick(view, Qt::Key_Home);
        QCOMPARE(view->currentIndex().row(), 0);
        QCOMPARE(panel->markedItems().size(), 1);
        const auto runSearch = [&](bool content, bool openHit = false, bool exact = false) {
            QTimer poll;
            bool started = false;
            connect(&poll, &QTimer::timeout, [&] {
                auto *dialog = QApplication::activeModalWidget();
                if (!dialog)
                    return;
                auto *tabs = dialog->findChild<QTabWidget *>();
                auto *tree = tabs ? qobject_cast<QTreeWidget *>(tabs->widget(0)) : nullptr;
                if (!tree)
                    return;
                if (!started) {
                    started = true;
                    QCOMPARE(tabs->count(), exact ? 1 : 2);
                    if (!exact) {
                        QCOMPARE(tabs->tabText(1), QString("Previous Results"));
                        tabs->setCurrentIndex(1);
                        QCOMPARE(qobject_cast<QTreeWidget *>(tabs->currentWidget())->topLevelItemCount(), content ? 3 : 2);
                        capture(dialog, "previous");
                    }
                    for (auto *edit : dialog->findChildren<QLineEdit *>()) {
                        if (edit->placeholderText().startsWith("Name fragment")) {
                            if (!exact)
                                QCOMPARE(edit->text(), QString("*.txt"));
                            edit->setText("*.txt");
                        }
                        if (edit->placeholderText().contains("UTF-8")) {
                            QVERIFY(!edit->isEnabled());
                            if (!exact)
                                QCOMPARE(edit->text(), QStringLiteral("\u00e4bcd"));
                        }
                    }
                    for (auto *box : dialog->findChildren<QCheckBox *>()) {
                        if (box->text() == "Contains") {
                            QVERIFY(!box->isChecked());
                            box->setChecked(content);
                        }
                    }
                    if (content) {
                        for (auto *edit : dialog->findChildren<QLineEdit *>())
                            if (edit->placeholderText().contains("UTF-8"))
                                edit->setText(QStringLiteral("\u00e4bcd"));
                        for (auto *box : dialog->findChildren<QCheckBox *>()) {
                            if (box->text() == "Case sensitive") {
                                QVERIFY(!box->isChecked());
                                box->setChecked(exact);
                            }
                        }
                    }
                    for (auto *button : dialog->findChildren<QPushButton *>())
                        if (button->text() == "Search")
                            button->click();
                    return;
                }
                if (tree->topLevelItemCount() != (exact ? 2 : 3))
                    return;
                poll.stop();
                QCOMPARE(tabs->currentIndex(), 0);
                QCOMPARE(tree->columnCount(), 2);
                QCOMPARE(tree->topLevelItem(0)->text(0), QString("report.txt"));
                QVERIFY(tree->topLevelItem(0)->text(1) != tree->topLevelItem(1)->text(1));
                auto *bar = dialog->findChild<QProgressBar *>();
                QCOMPARE(bar->isVisible(), content);
                if (content) {
                    QCOMPARE(bar->value(), 3);
                    QCOMPARE(bar->maximum(), 3);
                } else {
                    const auto labels = dialog->findChildren<QLabel *>();
                    QVERIFY(std::any_of(labels.begin(), labels.end(), [](auto *label) {
                        return label->text().contains("Items checked: 4");
                    }));
                }
                if (openHit) {
                    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
                        auto *hit = tree->topLevelItem(i);
                        if (hit->data(0, Qt::UserRole).toString() == root.filePath("docs/report.txt")) {
                            tree->setCurrentItem(hit);
                            QTest::keyClick(dialog->windowHandle(), Qt::Key_Return);
                            return;
                        }
                    }
                    return;
                }
                capture(dialog, content ? "text-search" : "search");
                dialog->resize(560, 380);
                capture(dialog, content ? "text-search-small" : "search-small");
                for (auto *button : dialog->findChildren<QPushButton *>())
                    if (button->text() == "Files to listbox")
                        button->click();
            });
            QTimer::singleShot(5000, &poll, [] {
                if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                    dialog->reject();
            });
            poll.start(50);
            QTest::keyClick(view, Qt::Key_F7, Qt::AltModifier);
        };
        runSearch(true, true, true);
        QTRY_COMPARE(panel->currentItem().absoluteFilePath(), root.filePath("docs/report.txt"));
        QTRY_VERIFY(panel->markedItems().isEmpty());
        QTRY_VERIFY(view->hasFocus());
        capture(&window, "search-jump");
        runSearch(false);
        QTRY_VERIFY(window.isActiveWindow());
        QTest::keyClick(view, Qt::Key_Backspace);
        QVERIFY(!panel->temporaryView());
        runSearch(true);
        QVERIFY(panel->temporaryView());
        QTRY_VERIFY(window.isActiveWindow());
        QTest::keyClick(view, Qt::Key_End);
        QCOMPARE(view->currentIndex().row(), 2);
        QVERIFY(panel->markedItems().isEmpty());
        QTest::keyClick(view, Qt::Key_Home);
        QCOMPARE(view->currentIndex().row(), 0);
        QVERIFY(panel->markedItems().isEmpty());
        capture(&window, "results-home-unmarked");
        QTest::keyClick(view, Qt::Key_Space);
        const auto marked = panel->markedItems();
        QCOMPARE(marked.size(), 1);
        QTest::keyClick(view, Qt::Key_End);
        QCOMPARE(panel->markedItems(), marked);
        capture(&window, "results-end-one-marked");
        QTest::keyClick(view, Qt::Key_Home);
        QCOMPARE(panel->markedItems(), marked);
        QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
        QCOMPARE(panel->markedItems().size(), 3);
        QTRY_COMPARE(panel->findChild<QLabel *>("paneTotals")->text(),
                     "Files 3/3    Folders 0/0    Bytes 15 / 15");
        QTest::keyClick(view, Qt::Key_End);
        capture(&window, "results");
        window.resize(870, 490);
        capture(&window, "results-small");
        QTest::keyClick(view, Qt::Key_Escape);
        QVERIFY(!panel->temporaryView());
        QCOMPARE(panel->directory(), root.filePath("docs"));
        const QList<QFileInfo> hits{QFileInfo(root.filePath("docs/report.txt")), QFileInfo(root.filePath("docs/notes/second.txt"))};
        panel->showResults(hits);
        QTest::keyClick(view, Qt::Key_Backspace);
        QVERIFY(!panel->temporaryView());
        panel->showResults(hits);
        QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
        QTimer::singleShot(100, &window, [] {
            auto *prompt = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            if (prompt)
                prompt->accept();
        });
        QTest::keyClick(view, Qt::Key_F5);
        QTRY_VERIFY(root.exists("out/report.txt") && root.exists("out/second.txt"));
        QTest::keyClick(view, Qt::Key_End);
        QTest::keyClick(view, Qt::Key_Return);
        QTRY_COMPARE(panel->directory(), root.filePath("docs/notes"));
        QCOMPARE(panel->currentItem().fileName(), QString("second.txt"));
        QVERIFY(panel->markedItems().isEmpty());
        capture(&window, "search-jump-small");
        QTRY_VERIFY(window.isActiveWindow());
        QTest::keyClick(view, Qt::Key_Left, Qt::AltModifier);
        QTRY_VERIFY(panel->resultView());
        QCOMPARE(panel->currentItem().absoluteFilePath(), root.filePath("docs/notes/second.txt"));
        QTest::keyClick(view, Qt::Key_Right, Qt::AltModifier);
        QTRY_COMPARE(panel->directory(), root.filePath("docs/notes"));
        QCOMPARE(panel->currentItem().fileName(), QString("second.txt"));
        QString dialogTitle;
        QTimer::singleShot(100, &window, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                dialogTitle = dialog->windowTitle();
                dialog->reject();
            }
        });
        QTest::keyClick(view, Qt::Key_M, Qt::ControlModifier);
        QCOMPARE(dialogTitle, QString("Multi-rename"));
        for (auto *action : window.menuBar()->actions()) {
            if (action->text() == "Commands" || action->text() == "Options") {
                auto *menu = action->menu();
                menu->popup(window.pos());
                capture(menu, action->text());
                menu->close();
            }
        }
        userSettings().clear();
    }

    void resultEditing()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkpath("out"));
        for (const QString folder : {"in/one", "in/two"}) {
            QVERIFY(root.mkpath(folder));
            QFile file(root.filePath(folder + "/same.txt"));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("abc"), 3);
        }
        userSettings().setValue("panes/left", root.filePath("in"));
        userSettings().setValue("panes/right", root.filePath("out"));
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), root.filePath("in"));
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 3);
        QTimer poll;
        bool started = false;
        connect(&poll, &QTimer::timeout, &poll, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *tree = dialog->findChild<QTreeWidget *>();
            if (!tree)
                return;
            if (!started) {
                started = true;
                auto *type = dialog->findChild<QComboBox *>();
                QVERIFY(type);
                QCOMPARE(type->currentText(), QString("All"));
                for (auto *button : dialog->findChildren<QPushButton *>())
                    if (button->text() == "Search")
                        button->click();
            } else if (tree->topLevelItemCount() == 4) {
                poll.stop();
                capture(dialog, "folders");
                for (auto *button : dialog->findChildren<QPushButton *>())
                    if (button->text() == "Files to listbox")
                        button->click();
            }
        });
        QTimer::singleShot(5000, &poll, [&] {
            if (poll.isActive() && QApplication::activeModalWidget())
                QApplication::activeModalWidget()->close();
        });
        poll.start(30);
        QTest::keyClick(view, Qt::Key_F7, Qt::AltModifier);
        QVERIFY(panel->resultView());
        QTRY_VERIFY(view->hasFocus());
        QTest::keyClick(view, Qt::Key_Period, Qt::ControlModifier);
        for (int i = 0; i < 2; ++i)
            QTRY_COMPARE(view->model()->index(i, 2).data().toString(), QString("3"));
        capture(&window, "folder-sizes");
        QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
        QCOMPARE(panel->markedItems().size(), 4);
        bool applied = false;
        QTimer::singleShot(150, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            dialog->findChild<QLineEdit *>()->setText("new-[N]");
            capture(dialog, "batch");
            dialog->resize(580, 390);
            capture(dialog, "batch-small");
            for (auto *button : dialog->findChildren<QPushButton *>()) {
                if (button->text() == "Rename" && button->isEnabled()) {
                    applied = true;
                    button->click();
                    return;
                }
            }
            dialog->reject();
        });
        QTest::keyClick(view, Qt::Key_M, Qt::ControlModifier);
        QVERIFY(applied);
        QVERIFY(panel->resultView());
        QCOMPARE(panel->markedItems().size(), 4);
        for (const auto &item : panel->markedItems()) {
            QVERIFY(item.fileName().startsWith("new-"));
            QVERIFY(QFileInfo::exists(item.absoluteFilePath()));
        }
        QCOMPARE(panel->operationItems().size(), 2);
        for (int i = 0; i < 2; ++i)
            QCOMPARE(view->model()->index(i, 2).data().toString(), QString("3"));
        QVERIFY(root.exists("in/new-one/new-same.txt"));
        QVERIFY(root.exists("in/new-two/new-same.txt"));
        QTRY_VERIFY(window.isActiveWindow());
        view->clearSelection();
        QTest::keyClick(view, Qt::Key_End);
        const auto before = panel->currentItem();
        QCOMPARE(before.fileName(), QString("new-same.txt"));
        QTest::keyClick(view, Qt::Key_F6, Qt::ShiftModifier);
        QTRY_VERIFY(qobject_cast<QLineEdit *>(QApplication::focusWidget()));
        auto *editor = qobject_cast<QLineEdit *>(QApplication::focusWidget());
        editor->setText("alpha.log");
        capture(&window, "inline-result");
        QTest::keyClick(window.windowHandle(), Qt::Key_Return);
        const auto renamed = before.absoluteDir().filePath("alpha.log");
        QTRY_COMPARE(panel->currentItem().absoluteFilePath(), renamed);
        QVERIFY(root.exists(renamed));
        QVERIFY(!root.exists(before.absoluteFilePath()));
        QCOMPARE(view->model()->rowCount(), 4);
        QSet<QString> paths;
        QTimer::singleShot(150, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *tabs = dialog->findChild<QTabWidget *>();
            tabs->setCurrentIndex(1);
            auto *tree = qobject_cast<QTreeWidget *>(tabs->currentWidget());
            for (int i = 0; i < tree->topLevelItemCount(); ++i)
                paths.insert(tree->topLevelItem(i)->data(0, Qt::UserRole).toString());
            capture(dialog, "renamed-previous");
            dialog->reject();
        });
        QTest::keyClick(view, Qt::Key_F7, Qt::AltModifier);
        QCOMPARE(paths.size(), 4);
        QVERIFY(paths.contains(renamed));
        for (const auto &path : paths)
            QVERIFY(root.exists(path));
        QTRY_VERIFY(view->hasFocus());
#ifdef Q_OS_LINUX
        QTimer attributes;
        connect(&attributes, &QTimer::timeout, &attributes, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog || dialog->windowTitle() != "Change attributes")
                return;
            attributes.stop();
            for (auto *box : dialog->findChildren<QCheckBox *>())
                if (box->text() == "Owner execute")
                    box->setChecked(true);
            capture(dialog, "permissions");
            dialog->accept();
        });
        attributes.start(30);
        QTest::keyClick(view, Qt::Key_T, Qt::ControlModifier);
        QTRY_VERIFY(!attributes.isActive());
        QTRY_COMPARE(view->currentIndex().siblingAtColumn(4).data().toString().mid(3, 1), QString("x"));
        QVERIFY(QFileInfo(renamed).isExecutable());
        QTRY_VERIFY(view->hasFocus());
#endif
        QTest::keyClick(view, Qt::Key_X, Qt::ControlModifier);
        QCOMPARE(QApplication::clipboard()->mimeData()->urls(), QList<QUrl>{QUrl::fromLocalFile(renamed)});
        QTest::keyClick(view, Qt::Key_Tab);
        QTRY_VERIFY(!view->hasFocus());
        QTest::keyClick(QApplication::focusWidget(), Qt::Key_V, Qt::ControlModifier);
        QTRY_VERIFY(root.exists("out/alpha.log"));
        QTRY_VERIFY(!root.exists(renamed));
        QTRY_COMPARE(view->model()->rowCount(), 3);
        QVERIFY(panel->resultView());
        userSettings().clear();
    }

    void searchResultOperations()
    {
        QTemporaryDir temp;
        QDir root(temp.path());
        QVERIFY(temp.isValid());
        QVERIFY(root.mkpath("nested"));
        QVERIFY(root.mkpath("out"));
        const auto first = root.filePath("same.txt");
        const auto second = root.filePath("nested/same.txt");
        QVERIFY(QFile(first).open(QIODevice::WriteOnly));
        QVERIFY(QFile(second).open(QIODevice::WriteOnly));
        userSettings().setValue("panes/left", root.path());
        userSettings().setValue("panes/right", root.filePath("out"));
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), root.path());
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 4);
        panel->showResults({QFileInfo(first), QFileInfo(second)});
        const auto moved = panel->currentItem().absoluteFilePath();
        const auto remaining = moved == first ? second : first;
        QString prompt;
        auto respond = [&](QMessageBox::StandardButton answer) {
            prompt.clear();
            QTimer::singleShot(100, &window, [answer, &prompt] {
                if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                    prompt = box->windowTitle();
                    box->button(answer)->click();
                }
            });
        };
        respond(QMessageBox::Cancel);
        QTest::keyClick(view, Qt::Key_F6);
        QCOMPARE(prompt, QString("Move items"));
        QVERIFY(root.exists(moved));
        QTRY_VERIFY(window.isActiveWindow());
        respond(QMessageBox::Yes);
        QTest::keyClick(view, Qt::Key_F6);
        QTRY_VERIFY(root.exists("out/same.txt"));
        QTRY_COMPARE(view->model()->rowCount(), 1);
        QCOMPARE(panel->currentItem().absoluteFilePath(), remaining);
        QTest::keyClick(view, Qt::Key_Escape);
        QTest::keyClick(view, Qt::Key_Left, Qt::AltModifier);
        QTRY_VERIFY(panel->resultView());
        QCOMPARE(view->model()->rowCount(), 1);
        QTRY_VERIFY(window.isActiveWindow());
        if (QFile::supportsMoveToTrash()) {
            for (auto key : {Qt::Key_F8, Qt::Key_Delete}) {
                respond(QMessageBox::Cancel);
                QTest::keyClick(view, key);
                QCOMPARE(prompt, QString("Move to trash"));
                QVERIFY(root.exists(remaining));
                QTRY_VERIFY(window.isActiveWindow());
            }
        }
        respond(QMessageBox::Yes);
        QTest::keyClick(view, Qt::Key_Delete, Qt::ShiftModifier);
        QTRY_VERIFY(!root.exists(remaining));
        QTRY_COMPARE(view->model()->rowCount(), 0);
        QVERIFY(panel->resultView());
        userSettings().clear();
    }

    void searchFilenameFragments()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        for (const QString &name : {"file.zip", "ZIPper.txt", "zip", "notes.txt"}) {
            QFile file(temp.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", temp.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), temp.path());
        QVERIFY(QDir(temp.path()).mkpath("zip-dir/subzip"));
        QVERIFY(QFile(temp.filePath("zip-dir/deep.zip")).open(QIODevice::WriteOnly));
        struct Case { QString mask, type; QStringList expected; };
        const QList<Case> cases{
            {"zip", "Files only", {"deep.zip", "file.zip", "zip", "ZIPper.txt"}},
            {"zip", "Folders only", {"[subzip]", "[zip-dir]"}},
            {"zip", "All", {"[subzip]", "[zip-dir]", "deep.zip", "file.zip", "zip", "ZIPper.txt"}},
            {"*.zip", "All", {"deep.zip", "file.zip"}},
            {".zip", "All", {"deep.zip", "file.zip"}},
            {"", "Files only", {"deep.zip", "file.zip", "notes.txt", "zip", "ZIPper.txt"}},
            {"absent", "Folders only", {}}
        };
        for (const auto &[mask, type, expected] : cases) {
            bool started = false, checked = false;
            QTimer poll;
            connect(&poll, &QTimer::timeout, [&] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog)
                    return;
                auto *tabs = dialog->findChild<QTabWidget *>();
                auto *tree = tabs ? qobject_cast<QTreeWidget *>(tabs->widget(0)) : nullptr;
                auto *field = dialog->findChild<QLineEdit *>();
                if (!tree || !field)
                    return;
                if (!started) {
                    started = true;
                    auto *scope = dialog->findChild<QComboBox *>();
                    QVERIFY(scope);
                    QCOMPARE(scope->currentText(), QString("All"));
                    scope->setCurrentText(type);
                    QCOMPARE(scope->currentText(), type);
                    field->setText(mask);
                    for (auto *button : dialog->findChildren<QPushButton *>())
                        if (button->text() == "Search")
                            button->click();
                    return;
                }
                const auto labels = dialog->findChildren<QLabel *>();
                if (std::none_of(labels.begin(), labels.end(), [](auto *label) {
                        return label->text().contains("Items found:");
                    }))
                    return;
                poll.stop();
                const auto close = qScopeGuard([dialog] { dialog->reject(); });
                QStringList names;
                for (int i = 0; i < tree->topLevelItemCount(); ++i)
                    names.append(tree->topLevelItem(i)->text(0));
                names.sort(Qt::CaseInsensitive);
                QCOMPARE(names, expected);
                if (mask == "zip")
                    capture(dialog, "filename-fragment-" + type);
                checked = true;
            });
            QTimer::singleShot(5000, &poll, [] {
                if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                    dialog->reject();
            });
            poll.start(50);
            QTest::keyClick(view, Qt::Key_F7, Qt::AltModifier);
            QVERIFY(checked);
            QTRY_VERIFY(window.isActiveWindow());
        }
    }

#ifdef Q_OS_WIN
    void editorSelection()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        const auto environment = QProcessEnvironment::systemEnvironment();
        const auto cleanup = qScopeGuard([&] {
            for (const char *key : {"ProgramFiles", "ProgramFiles(x86)", "PATH"}) {
                if (environment.contains(key))
                    qputenv(key, environment.value(key).toLocal8Bit());
                else
                    qunsetenv(key);
            }
            userSettings().remove("programs/editor");
        });
        qputenv("ProgramFiles", root.filePath("Program Files").toLocal8Bit());
        qputenv("ProgramFiles(x86)", root.filePath("x86").toLocal8Bit());
        qputenv("PATH", root.path().toLocal8Bit());
        QVERIFY(FilePrograms::automaticEditor().isEmpty());
        for (const QString &name : QStringList{"notepad++.exe", "x86/Notepad++/notepad++.exe",
                                               "Program Files/Notepad++/notepad++.exe"}) {
            const QString path = root.filePath(name);
            QVERIFY(root.mkpath(QFileInfo(path).absolutePath()));
            QVERIFY(QFile(path).open(QIODevice::WriteOnly));
            QCOMPARE(FilePrograms::automaticEditor(), path);
        }
        userSettings().setValue("programs/editor", root.filePath("missing.exe"));
        QVERIFY(!FilePrograms::openEditor(QFileInfo(root.filePath("example.txt"))));
        userSettings().remove("programs/editor");
        QTimer::singleShot(50, this, [] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                capture(dialog, "editor-settings");
                dialog->reject();
            }
        });
        FilePrograms::configure(nullptr);
    }
#elif defined(Q_OS_LINUX)
    void editorSelection()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkdir("bin"));
        QVERIFY(root.mkdir("files"));
        const QByteArray previousPath = qgetenv("PATH");
        const auto cleanup = qScopeGuard([previousPath] {
            qputenv("PATH", previousPath);
            userSettings().remove("programs");
            QDesktopServices::unsetUrlHandler("file");
        });
        const auto makeEditor = [&](const QString &name) {
            QFile script(root.filePath(name));
            if (!script.open(QIODevice::WriteOnly))
                return false;
            script.write("#!/bin/sh\nprintf '%s\\n%s\\n' \"$0\" \"$1\" > editor-result\n");
            script.close();
            return script.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        };
        QVERIFY(makeEditor("bin/subl"));
        QVERIFY(makeEditor("custom editor"));
        QFile file(root.filePath("files/file name.txt"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.close();
        QFile result(root.filePath("files/editor-result"));
        qputenv("PATH", root.filePath("bin").toLocal8Bit());
        userSettings().remove("programs/editor");
        userSettings().setValue("programs/viewer", root.filePath("custom editor"));
        userSettings().setValue("panes/left", QFileInfo(file).absolutePath());
        userSettings().setValue("panes/right", QFileInfo(file).absolutePath());
        userSettings().remove("window/size");
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), QFileInfo(file).absolutePath());
        panel->focusCreatedFolder(panel->directory(), QFileInfo(file).fileName());
        QTRY_COMPARE(panel->currentItem().absoluteFilePath(), file.fileName());
        QTest::keyClick(view, Qt::Key_F3);
        QVERIFY(!result.exists());
        for (auto *action : window.findChildren<QAction *>())
            QVERIFY(action->shortcut() != QKeySequence(Qt::Key_F3));
        capture(&window, "editor-window");
        window.resize(880, 540);
        capture(&window, "editor-window-small");
        QTest::keyClick(view, Qt::Key_F4);
        const QByteArray expected = root.filePath("bin/subl").toLocal8Bit() + '\n' + file.fileName().toLocal8Bit() + '\n';
        QTRY_COMPARE(QFileInfo(result).size(), expected.size());
        QVERIFY(result.open(QIODevice::ReadOnly));
        QCOMPARE(result.readAll(), expected);
        result.close();
        QVERIFY(result.remove());
        userSettings().setValue("programs/editor", root.filePath("custom editor"));
        QVERIFY(FilePrograms::openEditor(QFileInfo(file)));
        const QByteArray custom = root.filePath("custom editor").toLocal8Bit() + '\n' + file.fileName().toLocal8Bit() + '\n';
        QTRY_COMPARE(QFileInfo(result).size(), custom.size());
        QVERIFY(result.open(QIODevice::ReadOnly));
        QCOMPARE(result.readAll(), custom);
        result.close();
        userSettings().setValue("programs/editor", root.filePath("missing editor"));
        QVERIFY(!FilePrograms::openEditor(QFileInfo(file)));
        userSettings().remove("programs/editor");
        QVERIFY(QFile::remove(root.filePath("bin/subl")));
        QDesktopServices::setUrlHandler("file", this, "recordOpen");
        openedUrl_.clear();
        QVERIFY(FilePrograms::openEditor(QFileInfo(file)));
        QCOMPARE(openedUrl_.toLocalFile(), file.fileName());
        QTimer::singleShot(0, &window, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                capture(dialog, "editor-settings");
                dialog->accept();
            }
        });
        FilePrograms::configure(&window);
        QVERIFY(!userSettings().contains("programs/viewer"));
        // A delayed key press can process a zero-timeout timer before F1 opens Help.
        QString title;
        QTimer poll;
        connect(&poll, &QTimer::timeout, &poll, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog || !dialog->isVisible())
                return;
            poll.stop();
            title = dialog->windowTitle();
            capture(dialog, "editor-shortcuts");
            dialog->reject();
        });
        poll.start(15);
        QTest::keyClick(view, Qt::Key_F1);
        QCOMPARE(title, QStringLiteral("Keyboard shortcuts"));
    }

    void runExtensionlessFile()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QFile program(temp.filePath("test program"));
        QVERIFY(program.open(QIODevice::WriteOnly));
        QVERIFY(program.write("#!/bin/sh\nprintf done > marker\n") > 0);
        program.close();
        QVERIFY(program.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", temp.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        QTRY_COMPARE(view->model()->rowCount(view->rootIndex()), 2);
        QTest::keyClick(view, Qt::Key_End);
        QCOMPARE(view->currentIndex().data().toString(), QString("test program"));
        openedUrl_.clear();
        QDesktopServices::setUrlHandler("file", this, "recordOpen");
        const auto reset = qScopeGuard([] { QDesktopServices::unsetUrlHandler("file"); });
        QTest::keyClick(view, Qt::Key_Return);
        QTRY_COMPARE(QFileInfo(temp.filePath("marker")).size(), 4);
        QVERIFY(openedUrl_.isEmpty());

        QVERIFY(program.setPermissions(QFile::ReadOwner | QFile::WriteOwner));
        QTest::keyClick(view, Qt::Key_Return);
        QCOMPARE(openedUrl_.toLocalFile(), program.fileName());
        QVERIFY(program.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));

        QVERIFY(program.open(QIODevice::WriteOnly | QIODevice::Truncate));
        QVERIFY(program.write("#!/missing/interpreter\n") > 0);
        program.close();
        bool warned = false;
        QTimer poll;
        connect(&poll, &QTimer::timeout, &poll, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                poll.stop();
                warned = box->text().contains("test program");
                capture(box, "run-failed");
                box->accept();
            }
        });
        poll.start(15);
        QCOMPARE(view->currentIndex().data().toString(), QString("test program"));
        QTest::keyClick(view, Qt::Key_Return);
        QVERIFY(warned);
    }

    void overwriteSymbolicLink()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkdir("out"));
        QFile source(root.filePath("file"));
        QVERIFY(source.open(QIODevice::WriteOnly));
        QCOMPARE(source.write("original"), 8);
        source.close();
        const auto destination = root.filePath("out/file");
        QVERIFY(QFile::link(source.fileName(), destination));

        QWidget owner;
        QStringList answers{"Overwrite"};
        QTimer timer;
        answerOperation(timer, answers);
        FileTransferResult result;
        bool done = false;
        const auto copy = [&](const QString &from, const QString &to) {
            done = false;
            startFileTransfer(&owner, {QFileInfo(from)}, QFileInfo(from).absolutePath(), to, "file", TransferMode::Copy,
                              [&](const auto &r) { result = r; }, [&] { done = true; });
        };
        copy(source.fileName(), root.filePath("out"));
        QTRY_VERIFY(done);
        QVERIFY(answers.isEmpty());
        QVERIFY(result.failures.isEmpty());
        QVERIFY(!QFileInfo(destination).isSymLink());
        QCOMPARE(QFileInfo(destination).size(), 8);

        QVERIFY(QFile::remove(destination));
        QVERIFY(QFile::link(source.fileName(), destination));
        answers = {"Copy as links", "Skip"};
        copy(destination, root.path());
        QTRY_VERIFY(done);
        QCOMPARE(result.failures.size(), 1);
        QVERIFY(result.failures.first().contains("same file"));
        QVERIFY(source.open(QIODevice::ReadOnly));
        QCOMPARE(source.readAll(), QByteArray("original"));

        answers = {"Copy as links", "Skip"};
        copy(destination, root.filePath("out"));
        QTRY_VERIFY(done);
        QCOMPARE(result.failures.size(), 1);
        QVERIFY(result.failures.first().contains("same link"));
        QVERIFY(QFileInfo(destination).isSymLink());
    }

    void symbolicLinks()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkpath("tree/data"));
        QVERIFY(root.mkdir("out"));
        QFile file(root.filePath("tree/data/file"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("hello"), 5);
        file.close();
        const auto link = [&](const char *target, const char *name) {
            std::error_code ec;
            std::filesystem::create_symlink(target, QFileInfo(root.filePath(name)).filesystemFilePath(), ec);
            return !ec;
        };
        QVERIFY(link("data/file", "tree/alias"));
        QVERIFY(link("data", "tree/folder"));
        QVERIFY(link(".", "tree/loop"));
        QVERIFY(link("missing", "tree/broken"));
        QWidget owner;
        QStringList answers{"Copy as links"};
        QTimer timer;
        answerOperation(timer, answers);
        FileTransferResult result;
        bool done = false;
        auto copy = [&](const QString &name) {
            done = false;
            startFileTransfer(&owner, {QFileInfo(root.filePath("tree"))}, root.path(), root.filePath("out"), name, TransferMode::Copy,
                              [&](const auto &r) { result = r; }, [&] { done = true; });
        };
        copy("preserved");
        QTRY_VERIFY(done);
        QVERIFY(answers.isEmpty());
        QVERIFY(result.failures.isEmpty());
        QVERIFY(QFileInfo(root.filePath("out/preserved/broken")).isSymLink());
        QCOMPARE(QFileInfo(root.filePath("out/preserved/alias")).readSymLink(), QString("data/file"));
        QVERIFY(QFileInfo(root.filePath("out/preserved/folder")).isSymLink());

        QVERIFY(QFile::remove(root.filePath("out/preserved/alias")));
        QVERIFY(link("../../tree/data/file", "out/preserved/alias"));
        answers = {"Copy as links", "Overwrite all"};
        copy("preserved");
        QTRY_VERIFY(done);
        QVERIFY(answers.isEmpty());
        QVERIFY(result.failures.isEmpty());
        QCOMPARE(QFileInfo(root.filePath("out/preserved/alias")).readSymLink(), QString("data/file"));
        QCOMPARE(QFileInfo(root.filePath("out/preserved/broken")).readSymLink(), QString("missing"));
        QCOMPARE(QFileInfo(root.filePath("out/preserved/folder")).readSymLink(), QString("data"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("hello"));
        file.close();

        answers = {"Follow links", "Skip all"};
        copy("followed");
        QTRY_VERIFY(done);
        QVERIFY(answers.isEmpty());
        QCOMPARE(result.failures.size(), 2);
        QVERIFY(!QFileInfo(root.filePath("out/followed/folder")).isSymLink());
        QVERIFY(!QFileInfo(root.filePath("out/followed/alias")).isSymLink());
        QCOMPARE(QFileInfo(root.filePath("out/followed/alias")).size(), 5);
        QCOMPARE(QFileInfo(root.filePath("out/followed/folder/file")).size(), 5);
        QVERIFY(!root.exists("out/followed/loop"));
        answers = {"Abort"};
        copy("aborted");
        QTRY_VERIFY(done);
        QVERIFY(!root.exists("out/aborted"));

        // Moving and deleting links must leave their external targets intact.
        QVERIFY(link(root.filePath("tree/data").toUtf8().constData(), "out/external"));
        done = false;
        startFileTransfer(&owner, {QFileInfo(root.filePath("out/external"))}, root.filePath("out"), root.path(),
                          {}, TransferMode::Move, [&](const auto &r) { result = r; }, [&] { done = true; });
        QTRY_VERIFY(done);
        QVERIFY(result.failures.isEmpty());
        QVERIFY(QFileInfo(root.filePath("external")).isSymLink());
        QVERIFY(!QFileInfo(root.filePath("out/external")).isSymLink());
        done = false;
        startFileRemoval(&owner, {QFileInfo(root.filePath("external"))}, true,
                         [&](const auto &errors) { result.failures = errors; }, [&] { done = true; });
        QTRY_VERIFY(done);
        QVERIFY(result.failures.isEmpty());
        QVERIFY(!QFileInfo(root.filePath("external")).isSymLink());
        QCOMPARE(QFileInfo(root.filePath("tree/data/file")).size(), 5);
    }
#endif

    void skipReport_data()
    {
        QTest::addColumn<bool>("move");
        QTest::newRow("move") << true;
        QTest::newRow("copy") << false;
    }

    void skipReport()
    {
        QFETCH(bool, move);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkpath("tree/inner"));
        QVERIFY(root.mkpath("out/tree/inner"));
        QStringList skipped;
        for (int i = 0; i < 12; ++i) {
            const auto name = QString("tree/inner/file-%1").arg(i);
            QVERIFY(QFile(root.filePath(name)).open(QIODevice::WriteOnly));
            QVERIFY(QFile(root.filePath("out/" + name)).open(QIODevice::WriteOnly));
            skipped.append(QDir::toNativeSeparators(root.filePath(name)));
        }
        QVERIFY(QFile(root.filePath("tree/unique")).open(QIODevice::WriteOnly));
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", root.filePath("out"));
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), root.path());
        QTimer timer, poll;
        QList<QFileInfo> items;
        QStringList answers;
        QStringList expected;
#ifdef Q_OS_WIN
        const auto locked = root.filePath("out/protected.txt");
        const auto cleanup = qScopeGuard([&] {
            if (move)
                SetFileAttributesW(locked.toStdWString().c_str(), FILE_ATTRIBUTE_NORMAL);
        });
        if (move) {
            const auto incoming = root.filePath("protected.txt");
            QVERIFY(QFile(incoming).open(QIODevice::WriteOnly));
            QVERIFY(QFile(locked).open(QIODevice::WriteOnly));
            QVERIFY(SetFileAttributesW(locked.toStdWString().c_str(), FILE_ATTRIBUTE_READONLY));
            items.append(QFileInfo(incoming));
            answers << "Overwrite" << "Skip all";
            expected << "Read-only destination: " + QDir::toNativeSeparators(incoming);
        }
#endif
        items.append(QFileInfo(root.filePath("tree")));
        answers << "Skip all";
        for (const auto &path : skipped)
            expected << "Destination not overwritten: " + path;
        const auto blocked = root.filePath("blocked");
        QVERIFY(QFile(blocked).open(QIODevice::WriteOnly));
        QVERIFY(root.mkdir("out/blocked"));
        items.append(QFileInfo(blocked));
        answers << "Skip";
        expected << "The destination name belongs to a folder: " + QDir::toNativeSeparators(blocked);
        answerOperation(timer, answers);
        QStringList report;
        connect(&poll, &QTimer::timeout, &poll, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog || dialog->windowTitle() != "Skipped files")
                return;
            if (auto *list = dialog->findChild<QPlainTextEdit *>())
                report = list->toPlainText().split('\n');
            capture(dialog, move ? "move-skipped" : "copy-skipped");
            dialog->resize(540, 220);
            capture(dialog, move ? "move-skipped-small" : "copy-skipped-small");
            dialog->accept();
        });
        poll.start(15);
        panel->filesDropped(items, root.filePath("out"), move);
        QTRY_VERIFY(!report.isEmpty());
        QVERIFY(answers.isEmpty());
        report.sort();
        expected.sort();
        QCOMPARE(report, expected);
        QVERIFY(root.exists("out/tree/unique"));
        QCOMPARE(root.exists("tree/unique"), !move);
        for (const auto &path : skipped)
            QVERIFY(QFileInfo::exists(path));
    }

#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    void fileAttributes()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString a = temp.filePath("notes.txt");
        const QString b = temp.filePath("normal.txt");
        const QString folder = temp.filePath("Documents");
        QVERIFY(QDir().mkdir(folder));
        for (const auto &path : {a, b, folder + "/inside.txt"})
            QVERIFY(QFile(path).open(QIODevice::WriteOnly));
#ifdef Q_OS_WIN
        const auto cleanup = qScopeGuard([&] {
            for (const auto &path : {a, b, folder})
                SetFileAttributesW(path.toStdWString().c_str(), FILE_ATTRIBUTE_NORMAL);
        });
        QVERIFY(SetFileAttributesW(a.toStdWString().c_str(), FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_ARCHIVE));
        QVERIFY(SetFileAttributesW(b.toStdWString().c_str(), FILE_ATTRIBUTE_NORMAL));
        QVERIFY(SetFileAttributesW(folder.toStdWString().c_str(), FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM));
        const auto childFlags = fileAttributeText(folder + "/inside.txt");
#else
        QCOMPARE(::chmod(QFile::encodeName(a), 0640), 0);
        QCOMPARE(::chmod(QFile::encodeName(b), 0755), 0);
        QCOMPARE(::chmod(QFile::encodeName(folder), 01777), 0);
        QCOMPARE(fileAttributeText(folder), "drwxrwxrwt");
        QCOMPARE(::chmod(QFile::encodeName(folder), 0777), 0);
        QVERIFY(QFile::link(a, temp.filePath("link")));
        QCOMPARE(fileAttributeText(temp.filePath("missing")), "??????????");
#endif
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", temp.path());
        userSettings().remove("window/size");
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), temp.path());
        auto *model = view->model();
        const auto value = [&](const QString &name) {
            for (int i = 0; i < model->rowCount(view->rootIndex()); ++i) {
                const auto index = model->index(i, 0, view->rootIndex());
                if (index.data(QFileSystemModel::FileNameRole).toString() == name)
                    return index.siblingAtColumn(4).data().toString();
            }
            return QStringLiteral("missing");
        };
        QCOMPARE(model->columnCount(view->rootIndex()), 5);
        QCOMPARE(model->headerData(4, Qt::Horizontal).toString(), "Attr");
        QCOMPARE(value(".."), "");
        QVERIFY(view->isColumnHidden(4));
        capture(&window, "attributes-default");
        window.resize(1600, 640);
        QTRY_VERIFY(!view->isColumnHidden(4));
        // Pending directory updates can invalidate proxy indexes between resize events.
        const auto firstCellVisible = [&](int column) {
            const auto index = model->index(0, column, view->rootIndex());
            return index.isValid() && view->viewport()->rect().contains(view->visualRect(index));
        };
        QTRY_VERIFY(firstCellVisible(4));
        QTRY_VERIFY(!view->horizontalScrollBar()->isVisible());
        capture(&window, "attributes");
        window.resize(1599, 640);
        QTRY_VERIFY(view->isColumnHidden(4));
        window.showMaximized();
        QTRY_VERIFY(!view->isColumnHidden(4));
        window.showNormal();
        window.resize(880, 540);
        QTRY_VERIFY(view->isColumnHidden(4));
        QTRY_VERIFY(firstCellVisible(3));
        QTRY_VERIFY(!view->horizontalScrollBar()->isVisible());
        capture(&window, "attributes-small");
#ifdef Q_OS_LINUX
        QCOMPARE(value("notes.txt"), "-rw-r-----");
        QCOMPARE(value("normal.txt"), "-rwxr-xr-x");
        QCOMPARE(value("Documents"), "drwxrwxrwx");
        QCOMPARE(value("link"), "lrwxrwxrwx");
        panel->showResults({QFileInfo(a)});
        QTRY_COMPARE(model->rowCount(view->rootIndex()), 1);
        QTRY_COMPARE(value("notes.txt"), "-rw-r-----");
        QVERIFY(view->isColumnHidden(4));
#else
        QCOMPARE(value("notes.txt"), "ra--");
        QCOMPARE(value("normal.txt"), "----");
        QCOMPARE(value("Documents"), "--hs");
        QAction *change = nullptr;
        for (auto *action : window.findChildren<QAction *>())
            if (action->text() == "Change attributes...")
                change = action;
        QVERIFY(change);
        QVERIFY(!change->isEnabled());
        view->selectAll();
        QTRY_COMPARE(panel->markedItems().size(), 3);
        QTRY_VERIFY(change->isEnabled());
        QTimer poll;
        bool handled = false;
        bool mixed = false;
        bool cancel = true;
        connect(&poll, &QTimer::timeout, &poll, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog || dialog->windowTitle() != "Change attributes")
                return;
            const auto boxes = dialog->findChildren<QCheckBox *>();
            handled = true;
            if (boxes.size() != 4) {
                dialog->reject();
                return;
            }
            mixed = std::all_of(boxes.begin(), boxes.end(), [](auto *box) {
                return box->checkState() == Qt::PartiallyChecked;
            });
            capture(dialog, "change-attributes");
            boxes.at(2)->setChecked(true);
            boxes.at(3)->setChecked(false);
            if (cancel)
                dialog->reject();
            else
                dialog->accept();
        });
        poll.start(15);
        change->trigger();
        QTRY_VERIFY(handled);
        QVERIFY(mixed);
        QCOMPARE(fileAttributeText(a), "ra--");
        QCOMPARE(fileAttributeText(b), "----");
        QCOMPARE(fileAttributeText(folder), "--hs");
        handled = cancel = false;
        change->trigger();
        QTRY_VERIFY(handled);
        QTRY_COMPARE(value("Documents"), "--h-");
        QTRY_COMPARE(value("normal.txt"), "--h-");
        QTRY_COMPARE(value("notes.txt"), "rah-");
        QTRY_COMPARE(panel->markedItems().size(), 3);
        QCOMPARE(fileAttributeText(folder + "/inside.txt"), childFlags);
#endif
    }
#endif

#ifdef Q_OS_WIN
    void readOnlyConflicts_data()
    {
        QTest::addColumn<bool>("copy");
        QTest::addColumn<bool>("skipAll");
        QTest::newRow("overwrite") << true << false;
        QTest::newRow("skip-overwrite") << true << true;
        QTest::newRow("remove") << false << false;
        QTest::newRow("skip-remove") << false << true;
    }

    void readOnlyConflicts()
    {
        QFETCH(bool, copy);
        QFETCH(bool, skipAll);
        QTemporaryDir source, dest;
        QVERIFY(source.isValid() && dest.isValid());
        QList<QFileInfo> items;
        const auto cleanup = qScopeGuard([&] {
            for (const auto &item : items)
                for (const auto &path : {item.filePath(), dest.filePath(item.fileName())})
                    SetFileAttributesW(path.toStdWString().c_str(), FILE_ATTRIBUTE_NORMAL);
        });
        for (int i = 0; i < 5; ++i) {
            const auto name = QString("pack-%1.idx").arg(i);
            items.append(QFileInfo(source.filePath(name)));
            QFile input(source.filePath(name));
            QVERIFY(input.open(QIODevice::WriteOnly));
            input.write("new");
            input.close();
            if (i < 4)
                QVERIFY(SetFileAttributesW(input.fileName().toStdWString().c_str(), FILE_ATTRIBUTE_READONLY));
            if (copy) {
                QFile output(dest.filePath(name));
                QVERIFY(output.open(QIODevice::WriteOnly));
                output.write("old");
                output.close();
                if (i < 4)
                    QVERIFY(SetFileAttributesW(output.fileName().toStdWString().c_str(), FILE_ATTRIBUTE_READONLY));
            }
        }
        QWidget owner;
        QTimer timer;
        const QString verb = copy ? "Overwrite" : "Remove";
        QStringList answers;
        if (copy)
            answers << "Overwrite all";
        if (skipAll)
            answers << "Skip all";
        else
            answers << "Skip" << verb << verb + " all";
        int prompts = 0;
        bool validPrompt = true;
        connect(&timer, &QTimer::timeout, &timer, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            if (dialog->windowTitle() == verb + " read-only file") {
                ++prompts;
                const auto path = copy ? dest.filePath(items.at(prompts - 1).fileName()) : items.at(prompts - 1).filePath();
                const auto expected = (copy ? QString("The destination file is read-only: ")
                                            : QString("The file is read-only: ")) + QDir::toNativeSeparators(path);
                const auto labels = dialog->findChildren<QLabel *>();
                validPrompt &= std::any_of(labels.begin(), labels.end(), [&](auto *label) { return label->text() == expected; });
                for (auto *button : dialog->findChildren<QPushButton *>())
                    validPrompt &= !button->text().startsWith("Show process");
                if (answers.isEmpty())
                    dialog->reject();
            } else if (dialog->windowTitle().endsWith("failed")) {
                dialog->reject();
            }
        });
        answerOperation(timer, answers);
        bool done = false;
        QStringList skipped;
        if (copy)
            startFileTransfer(&owner, items, source.path(), dest.path(), {}, TransferMode::Copy,
                              [&](const auto &r) { skipped = r.skippedFiles + r.failures; }, [&] { done = true; });
        else
            startFileRemoval(&owner, items, true, [&](const auto &errors) { skipped = errors; }, [&] { done = true; });
        QTRY_VERIFY(done);
        QVERIFY(validPrompt);
        QVERIFY(answers.isEmpty());
        QCOMPARE(prompts, skipAll ? 1 : 3);
        QCOMPARE(skipped.size(), skipAll ? 4 : 1);
        for (int i = 0; i < items.size(); ++i) {
            const auto &item = items.at(i);
            const bool keep = i == 0 || (skipAll && i < 4);
            if (keep)
                QCOMPARE(skipped.at(i), (copy ? QString("Read-only destination: ") : QString("Read-only file: "))
                    + QDir::toNativeSeparators(item.filePath()));
            QCOMPARE(QFileInfo::exists(item.filePath()), copy || keep);
            if (copy || keep)
                QCOMPARE(isReadOnlyFile(item.filePath()), i < 4);
            if (copy) {
                QFile output(dest.filePath(item.fileName()));
                QVERIFY(output.open(QIODevice::ReadOnly));
                QCOMPARE(output.readAll(), keep ? "old" : "new");
            }
        }
    }

    void retryLocked_data()
    {
        QTest::addColumn<QString>("operation");
        for (const auto *name : {"copy", "move", "delete", "readonly", "cleanup", "missing-copy", "overwrite"})
            QTest::newRow(name) << QString::fromLatin1(name);
    }

    void retryLocked()
    {
        QFETCH(QString, operation);
        QTemporaryDir source;
        QVERIFY(source.isValid());
        const bool missingCopy = operation == "missing-copy";
        const bool cleanup = operation == "cleanup" || missingCopy;
        QTemporaryDir dest((cleanup ? QDir::currentPath() : source.path()) + "/retry-XXXXXX");
        QVERIFY(dest.isValid());
        if (cleanup && source.path().left(2).compare(dest.path().left(2), Qt::CaseInsensitive) == 0)
            QSKIP("Run the build and Windows temp directory on different drives.");
        const auto path = source.filePath("locked.txt");
        const auto output = dest.filePath("locked.txt");
        const bool readOnly = operation == "readonly";
        const bool overwrite = operation == "overwrite";
        const bool remove = operation == "delete" || readOnly;
        const bool copy = operation == "copy" || overwrite;
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("incoming");
        file.close();
        if (overwrite)
            QVERIFY(QFile(output).open(QIODevice::WriteOnly));
        const auto name = (overwrite ? output : path).toStdWString();
        HANDLE lock = INVALID_HANDLE_VALUE;
        const auto unlock = [&] {
            if (lock != INVALID_HANDLE_VALUE) {
                CloseHandle(lock);
                lock = INVALID_HANDLE_VALUE;
            }
            if (readOnly)
                SetFileAttributesW(name.c_str(), FILE_ATTRIBUTE_NORMAL);
        };
        const auto release = qScopeGuard([&] {
            unlock();
            if (cleanup) {
                SetFileAttributesW(name.c_str(), FILE_ATTRIBUTE_NORMAL);
                SetFileAttributesW(output.toStdWString().c_str(), FILE_ATTRIBUTE_NORMAL);
            }
        });
        if (readOnly || cleanup)
            QVERIFY(SetFileAttributesW(name.c_str(), FILE_ATTRIBUTE_READONLY));
        if (!cleanup) {
            lock = CreateFileW(name.c_str(), GENERIC_READ, readOnly ? FILE_SHARE_READ | FILE_SHARE_WRITE : 0,
                               nullptr, OPEN_EXISTING, 0, nullptr);
            QVERIFY(lock != INVALID_HANDLE_VALUE);
        }
        QWidget owner;
        QTimer timer;
        QStringList answers;
        if (overwrite)
            answers << "Overwrite";
        if (readOnly)
            answers << "Remove";
        answerOperation(timer, answers);
        QString result;
        int retries = 0;
        bool restored = false;
        bool unexpectedLookup = false;
        bool checkedCleanup = false;
        connect(&timer, &QTimer::timeout, &timer, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            if (auto *box = qobject_cast<QMessageBox *>(dialog)) {
                if (box->text().startsWith("Checking"))
                    return;
                result = box->text();
                capture(box, readOnly ? "no-process" : "file-process");
                box->accept();
                return;
            }
            if (cleanup && dialog->windowTitle() == "Move read-only file") {
                // Wait for the initial rename to report a different volume before blocking deletion.
                lock = CreateFileW(name.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   nullptr, OPEN_EXISTING, 0, nullptr);
                answers << "Move";
                return;
            }
            if (!dialog->windowTitle().endsWith("failed"))
                return;
            if (missingCopy && retries) {
                for (auto *button : dialog->findChildren<QPushButton *>())
                    unexpectedLookup |= button->text().startsWith("Show process");
                dialog->reject();
                return;
            }
            const bool inspect = (readOnly || operation == "copy" || overwrite) && result.isEmpty();
            for (auto *button : dialog->findChildren<QPushButton *>()) {
                if (!button->text().startsWith(inspect ? "Show process (" : "Retry ("))
                    continue;
                if (inspect) {
                    if (readOnly) {
                        restored = isReadOnlyFile(path);
                        unlock();
                    }
                    capture(dialog, "retry");
                    dialog->resize(430, 210);
                    capture(dialog, "retry-small");
                } else {
                    if (++retries > 2) {
                        dialog->reject();
                        return;
                    }
                    if (cleanup)
                        checkedCleanup = QFileInfo::exists(output);
                    if (missingCopy) {
                        SetFileAttributesW(output.toStdWString().c_str(), FILE_ATTRIBUTE_NORMAL);
                        QFile::remove(output);
                    }
                    if (operation != "move" || retries == 2)
                        unlock();
                }
                button->click();
                return;
            }
            dialog->reject();
        });
        QStringList failures;
        bool done = false;
        if (remove)
            startFileRemoval(&owner, {QFileInfo(path)}, true, [&](const auto &errors) { failures = errors; },
                             [&] { done = true; });
        else
            startFileTransfer(&owner, {QFileInfo(path)}, source.path(), dest.path(), {},
                              copy ? TransferMode::Copy : TransferMode::Move,
                              [&](const auto &r) { failures = r.failures; }, [&] { done = true; });
        QTRY_VERIFY_WITH_TIMEOUT(done, 15000);
        if (missingCopy) {
            QVERIFY(!unexpectedLookup);
            QVERIFY(checkedCleanup);
            QCOMPARE(failures.size(), 1);
            QVERIFY(failures.first().contains("destination changed"));
            QVERIFY(QFileInfo::exists(path));
            QVERIFY(!QFileInfo::exists(output));
            return;
        }
        QVERIFY2(failures.isEmpty(), qPrintable(failures.join('\n')));
        QCOMPARE(retries, operation == "move" ? 2 : 1);
        QCOMPARE(QFileInfo::exists(path), copy);
        if (readOnly) {
            QVERIFY(restored);
            QCOMPARE(result, "Could not detect the owning process.");
        } else if (copy) {
            QVERIFY2(result.contains(QString("PID %1").arg(QCoreApplication::applicationPid())), qPrintable(result));
        }
        if (cleanup)
            QVERIFY(checkedCleanup);
        if (!remove) {
            QFile check(output);
            QVERIFY(check.open(QIODevice::ReadOnly));
            QCOMPARE(check.readAll(), "incoming");
        }
    }

    void readOnlyMoveLocked()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkdir("out"));
        const auto path = root.filePath("locked.txt");
        QVERIFY(QFile(path).open(QIODevice::WriteOnly));
        const auto name = path.toStdWString();
        QVERIFY(SetFileAttributesW(name.c_str(), FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN));
        const auto reset = qScopeGuard([&] { SetFileAttributesW(name.c_str(), FILE_ATTRIBUTE_NORMAL); });
        const HANDLE lock = CreateFileW(name.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                        nullptr, OPEN_EXISTING, 0, nullptr);
        QVERIFY(lock != INVALID_HANDLE_VALUE);
        const auto close = qScopeGuard([&] { CloseHandle(lock); });
        QWidget owner;
        QTimer timer;
        QStringList answers{"Move", "Skip"};
        answerOperation(timer, answers);
        FileTransferResult result;
        bool done = false;
        startFileTransfer(&owner, {QFileInfo(path)}, root.path(), root.filePath("out"), {}, TransferMode::Move,
                          [&](const auto &r) { result = r; }, [&] { done = true; });
        QTRY_VERIFY(done);
        QVERIFY(answers.isEmpty());
        QCOMPARE(result.failures.size(), 1);
        QVERIFY(!root.exists("out/locked.txt"));
        QVERIFY(isReadOnlyFile(path));
        QVERIFY(GetFileAttributesW(name.c_str()) & FILE_ATTRIBUTE_HIDDEN);
    }

    void readOnlyMoves_data()
    {
        QTest::addColumn<bool>("crossVolume");
        QTest::addColumn<bool>("skipAll");
        QTest::newRow("replace") << false << false;
        QTest::newRow("skip-destinations") << false << true;
        QTest::newRow("cross-volume") << true << false;
        QTest::newRow("skip-sources") << true << true;
    }

    void readOnlyMoves()
    {
        QFETCH(bool, crossVolume);
        QFETCH(bool, skipAll);
        QTemporaryDir source;
        QVERIFY(source.isValid());
        QTemporaryDir dest((crossVolume ? QDir::currentPath() : source.path()) + "/move-XXXXXX");
        QVERIFY(dest.isValid());
        if (crossVolume && source.path().left(2).compare(dest.path().left(2), Qt::CaseInsensitive) == 0)
            QSKIP("Run the build and Windows temp directory on different drives.");
        QList<QFileInfo> items;
        const auto cleanup = qScopeGuard([&] {
            for (const auto &item : items) {
                for (const auto &path : {item.absoluteFilePath(), dest.filePath(item.fileName())})
                    if (isReadOnlyFile(path))
                        SetFileAttributesW(path.toStdWString().c_str(), FILE_ATTRIBUTE_NORMAL);
            }
        });
        for (int i = 0; i < 5; ++i) {
            const auto name = QString("file-%1.txt").arg(i);
            QFile file(source.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("incoming");
            file.close();
            items.append(QFileInfo(file));
            if (i == 4)
                continue;
            if (!crossVolume) {
                QFile old(dest.filePath(name));
                QVERIFY(old.open(QIODevice::WriteOnly));
                old.write("old");
            }
            const auto path = crossVolume ? file.fileName() : dest.filePath(name);
            QVERIFY(SetFileAttributesW(path.toStdWString().c_str(), FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_ARCHIVE));
        }
        QWidget owner;
        QStringList answers = skipAll ? QStringList{"Skip all"} : QStringList{"Skip", "Move", "Move all"};
        if (!crossVolume)
            answers.prepend("Overwrite all");
        QTimer timer;
        connect(&timer, &QTimer::timeout, &timer, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (dialog && dialog->windowTitle() == "Move failed")
                dialog->reject();
        });
        answerOperation(timer, answers);
        bool done = false;
        FileTransferResult result;
        startFileTransfer(&owner, items, source.path(), dest.path(), {}, TransferMode::Move,
                          [&](const auto &r) { result = r; }, [&] { done = true; });
        QTRY_VERIFY(done);
        QVERIFY2(result.failures.isEmpty(), qPrintable(result.failures.join(u'\n')));
        QVERIFY(answers.isEmpty());
        QCOMPARE(result.skippedFiles.size(), skipAll ? 4 : 1);
        for (int i = 0; i < result.skippedFiles.size(); ++i)
            QCOMPARE(result.skippedFiles.at(i), (crossVolume ? QStringLiteral("Read-only source: ")
                : QStringLiteral("Read-only destination: ")) + QDir::toNativeSeparators(items.at(i).absoluteFilePath()));
        for (int i = 0; i < items.size(); ++i) {
            const auto &item = items.at(i);
            const bool skipped = i == 0 || (skipAll && i < 4);
            QCOMPARE(QFileInfo::exists(item.filePath()), skipped);
            QFile output(dest.filePath(item.fileName()));
            if (skipped && crossVolume) {
                QVERIFY(!output.exists());
                QVERIFY(isReadOnlyFile(item.filePath()));
            } else {
                QVERIFY(output.open(QIODevice::ReadOnly));
                QCOMPARE(output.readAll(), skipped ? "old" : "incoming");
                QCOMPARE(isReadOnlyFile(output.fileName()), i < 4 && (skipped || crossVolume));
            }
        }
    }
#endif

    void operationErrors()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkpath("out/tree/conflict"));
        QVERIFY(root.mkdir("tree"));
        for (const auto &name : {"tree/conflict", "tree/ok"}) {
            QFile file(root.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
        }
        QWidget owner;
        QStringList answers{"Skip"};
        QTimer timer;
        answerOperation(timer, answers);
        QStringList failures;
        bool done = false;
        for (bool move : {false, true}) {
            done = false;
            answers = {"Skip"};
            startFileTransfer(&owner, {QFileInfo(root.filePath("tree"))}, root.path(), root.filePath("out"), {}, move ? TransferMode::Move : TransferMode::Copy,
                              [&](const auto &r) { failures = r.failures; }, [&] { done = true; });
            QTRY_VERIFY(done);
            QCOMPARE(failures.size(), 1);
            QVERIFY(failures.first().contains("conflict"));
            QVERIFY(root.exists("tree/conflict"));
            QVERIFY(root.exists("out/tree/ok"));
            QCOMPARE(root.exists("tree/ok"), !move);
            QVERIFY(root.remove("out/tree/ok"));
        }
        QList<QFileInfo> items;
        for (int i = 0; i < 12; ++i)
            items.append(QFileInfo(root.filePath(QString::number(i))));
        items.append(QFileInfo(root.filePath("tree")));
        for (bool abort : {true, false}) {
            done = false;
            answers = abort ? QStringList{"Abort"} : QStringList{"Skip", "Skip all"};
            startFileRemoval(&owner, items, true, [&](const auto &r) { failures = r; }, [&] { done = true; });
            QTRY_VERIFY(done);
            QVERIFY(answers.isEmpty());
            QCOMPARE(failures.size(), abort ? 1 : 12);
            QCOMPARE(root.exists("tree"), abort);
        }
    }

    void changedItems()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        const auto write = [&](const QString &path, const QByteArray &data) {
            QVERIFY(root.mkpath(QFileInfo(path).path()));
            QFile file(root.filePath(path));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(data), data.size());
        };
        const auto read = [&](const QString &path) {
            QFile file(root.filePath(path));
            return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray("unreadable");
        };
        // Change the files once the operation is planned but before it touches them.
        QString output = root.filePath("out");
        const auto run = [&](std::optional<TransferMode> mode, const QStringList &replies) {
            write("tree/gone", "gone");
            write("tree/grown", "old");
            write("tree/same", "same");
            QWidget owner;
            QStringList answers = replies;
            QTimer timer;
            answerOperation(timer, answers);
            FileConflicts conflicts(&owner, "Test");
            FileOperations::TransferProgress state;
            bool changed = false;
            const CancellationCheck change = [&] {
                if (!changed && !state.snapshot().preparing) {
                    changed = true;
                    QFile::remove(root.filePath("tree/gone"));
                    QFile file(root.filePath("tree/grown"));
                    if (file.open(QIODevice::Append))
                        file.write(" and new");
                }
                return false;
            };
            const QFileInfo tree(root.filePath("tree"));
            auto job = QtConcurrent::run([&] {
                return mode ? FileOperations::runTransfer({tree}, root.path(), output, {}, *mode, state,
                                                          conflicts, change).failures
                            : FileOperations::runRemoval({tree}, true, state, conflicts, change);
            });
            while (!job.isFinished())
                QTest::qWait(5);
            return job.result();
        };
        QVERIFY(root.mkdir("out"));
        auto failures = run(TransferMode::Copy, {"Skip"});
        QCOMPARE(failures.size(), 1);
        QVERIFY(failures.first().contains("gone"));
        QVERIFY(!failures.first().contains("planned"));
        QCOMPARE(read("out/tree/grown"), "old and new");
        QCOMPARE(read("out/tree/same"), "same");

        // Overwriting must not remove the destination of a file that has gone.
        write("out/tree/gone", "keep");
        write("out/tree/grown", "replace");
        failures = run(TransferMode::Copy, {"Overwrite all", "Skip all"});
        QCOMPARE(failures.size(), 1);
        QCOMPARE(read("out/tree/gone"), "keep");
        QCOMPARE(read("out/tree/grown"), "old and new");

        QVERIFY(QDir(root.filePath("out/tree")).removeRecursively());
        write("out/tree/other", "merge");
        failures = run(TransferMode::Move, {"Skip"});
        QCOMPARE(failures.size(), 1);
        QCOMPARE(read("out/tree/grown"), "old and new");
        QVERIFY(!root.exists("tree"));

#ifdef Q_OS_LINUX
        // A different file system copies each file before removing its source.
        QTemporaryDir other("/dev/shm/commander-XXXXXX");
        if (other.isValid() && QStorageInfo(other.path()).device() != QStorageInfo(temp.path()).device()) {
            output = other.path();
            failures = run(TransferMode::Move, {"Skip"});
            QCOMPARE(failures.size(), 1);
            QCOMPARE(read(other.filePath("tree/grown")), "old and new");
            QVERIFY(!root.exists("tree"));
        }
#endif

        failures = run({}, {"Skip"});
        QCOMPARE(failures.size(), 1);
        QVERIFY(failures.first().contains("gone"));
        // A failed item keeps its folder. Changed files are still deleted.
        QCOMPARE(QDir(root.filePath("tree")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList());
        QVERIFY(root.exists("tree"));
    }

    void failureSummary_data()
    {
        QTest::addColumn<bool>("permanent");
        QTest::newRow("trash") << false;
        QTest::newRow("permanent") << true;
    }

    void failureSummary()
    {
        QFETCH(bool, permanent);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QList<QFileInfo> missing;
        for (int i = 1; i <= 12; ++i)
            missing.append(QFileInfo(temp.filePath(QString("item-%1").arg(i))));
        QWidget owner;
        QStringList failures;
        QStringList answers{"Skip all"};
        QTimer timer;
        answerOperation(timer, answers);
        bool done = false;
        startFileRemoval(&owner, missing, permanent, [&](const auto &errors) { failures = errors; },
                         [&] { done = true; });
        QTRY_VERIFY(done);
        QVERIFY(answers.isEmpty());
        QCOMPARE(failures.size(), missing.size());
        for (int i = 0; i < failures.size(); ++i)
            QVERIFY(failures.at(i).endsWith(": " + QDir::toNativeSeparators(missing.at(i).absoluteFilePath())));
        bool checked = false;
        QTimer::singleShot(0, &owner, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            const auto close = qScopeGuard([dialog] { dialog->accept(); });
            auto *preview = dialog->findChild<QPlainTextEdit *>();
            QVERIFY(preview);
            QCOMPARE(preview->toPlainText(), failures.join('\n'));
            capture(dialog, "failure-summary");
            dialog->resize(520, 240);
            capture(dialog, "failure-summary-small");
            QVERIFY(preview->isReadOnly());
            preview->setFocus();
            QTest::keyClick(preview, Qt::Key_Right);
            QCOMPARE(preview->textCursor().position(), 1);
            QTest::keyClick(preview, Qt::Key_Down);
            QCOMPARE(preview->textCursor().blockNumber(), 1);
            QTest::keyClick(preview, Qt::Key_Home);
            QCOMPARE(preview->textCursor().positionInBlock(), 0);
            QTest::keyClick(preview, Qt::Key_End, Qt::ShiftModifier);
            QCOMPARE(preview->textCursor().selectedText(), failures.at(1));
            QTest::keyClick(preview, Qt::Key_Left, Qt::ShiftModifier);
            QCOMPARE(preview->textCursor().selectedText(), failures.at(1).chopped(1));
            QTest::keyClick(preview, Qt::Key_Home, Qt::ShiftModifier);
            QVERIFY(!preview->textCursor().hasSelection());
            const auto anchor = preview->textCursor().anchor();
            QTest::keyClick(preview, Qt::Key_PageDown, Qt::ShiftModifier);
            QVERIFY(preview->textCursor().blockNumber() > 1);
            QCOMPARE(preview->textCursor().anchor(), anchor);
            const int bottom = preview->textCursor().position();
            QTest::keyClick(preview, Qt::Key_PageUp, Qt::ShiftModifier);
            QVERIFY(preview->textCursor().position() < bottom);
            QCOMPARE(preview->textCursor().anchor(), anchor);
            QCOMPARE(preview->toPlainText(), failures.join('\n'));
            for (auto *button : dialog->findChildren<QPushButton *>())
                QVERIFY(button->text() != "Show all");
            checked = true;
        });
        reportFailures(&owner, "Delete items", "deleted", failures);
        QVERIFY(checked);
    }

    void directCopy()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkdir("out"));
        QFile input(root.filePath("data"));
        QVERIFY(input.open(QIODevice::WriteOnly));
        const QByteArray bytes(4 * 1024 * 1024, 'x');
        QCOMPARE(input.write(bytes), bytes.size());
        input.close();
        QFile output(root.filePath("out/data"));
        bool cancel = false;
        bool visible = false;
        transferFile(input.fileName(), output.fileName(), [&] { return cancel; }, [&](qint64 count) {
            if (count > 0) {
                visible = output.exists();
                cancel = true;
            }
        });
        QVERIFY(visible);
        QVERIFY(!output.exists());
        QVERIFY(input.exists());

        QVERIFY(output.open(QIODevice::WriteOnly));
        QCOMPARE(output.write("old"), 3);
        output.close();
        QVERIFY(!transferFile(input.fileName(), output.fileName(), [] { return false; }, [](qint64) {}).isEmpty());
        QCOMPARE(output.size(), 3);
        QWidget owner;
        QStringList answers{"Overwrite"};
        QTimer timer;
        answerOperation(timer, answers);
        bool done = false;
        FileTransferResult result;
        startFileTransfer(&owner, {QFileInfo(input)}, root.path(), root.filePath("out"), {}, TransferMode::Copy,
                          [&](const auto &r) { result = r; }, [&] { done = true; });
        QTRY_VERIFY(done);
        QVERIFY(answers.isEmpty());
        QVERIFY(result.failures.isEmpty());
        QVERIFY(output.open(QIODevice::ReadOnly));
        QCOMPARE(output.readAll(), bytes);
        QVERIFY(input.exists());
    }

    void moveTree()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkpath("source/tree/tree/empty"));
        QVERIFY(root.mkdir("destination"));
        QFile file(root.filePath("source/tree/tree/data"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("bytes"), 5);
        file.close();
        QWidget owner;
        const QString source = root.filePath("source");
        const QList<QFileInfo> items{QFileInfo(root.filePath("source/tree"))};
        bool done = false;
        FileTransferResult result;
        auto report = [&](const auto &r) { result = r; done = true; };
        QStringList answers{"Skip"};
        QTimer timer;
        answerOperation(timer, answers);
        startFileTransfer(&owner, items, source, root.path(), "source", TransferMode::Copy, report, [] {});
        QTRY_VERIFY(done);
        QVERIFY(!result.failures.isEmpty());
        QVERIFY(!root.exists("source/tree/data"));
        FileOperations::TransferProgress progress;
        FileConflicts conflicts(&owner, "Move");
        auto moved = QtConcurrent::run([&] {
            return FileOperations::runTransfer(items, source, root.filePath("destination"), {}, TransferMode::Move,
                                               progress, conflicts, [] { return false; });
        });
        QTRY_VERIFY(moved.isFinished());
        result = moved.result();
        QCOMPARE(progress.snapshot().totalFiles, 0); // Whole-tree rename bypassed planning.
        QVERIFY(result.failures.isEmpty());
        QVERIFY(!root.exists("source/tree"));
        QVERIFY(root.exists("destination/tree/tree/empty"));
        const auto stats = scanDirectory(root.path(), [] { return false; });
        QCOMPARE(stats.files, 1);
        QCOMPARE(stats.bytes, 5);
    }

    void quickViewLiveCounts()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkpath("tree/branch/empty"));
        for (int i = 0; i < 32; ++i) {
            QFile file(root.filePath(QString("tree/branch/%1.txt").arg(i)));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(QByteArray(100, 'a')), 100);
        }
        QFile next(root.filePath("next.txt"));
        QVERIFY(next.open(QIODevice::WriteOnly));
        const auto sample = QStringLiteral("2024-10-11  Замінив плівку на екрані.\n"
                                           "2024-10-12  Перевірка з’єднання завершена.\n"
                                           "2024-10-13  Flight_01     12 345 678 bytes");
        next.write(sample.toUtf8());
        next.close();

        userSettings().setValue("panes/left", root.path());
        userSettings().setValue("panes/right", root.path());
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), root.path());
        panel->focusCreatedFolder(root.path(), "tree");
        QTRY_COMPARE(panel->currentItem().fileName(), "tree");
        auto *preview = window.findChild<QPlainTextEdit *>();
        QVERIFY(preview);
        QString partial;
        connect(preview, &QPlainTextEdit::textChanged, &window, [&] {
            const auto text = preview->toPlainText();
            if (text.contains("Counting folder contents") && !text.startsWith("Subfolders: 0")
                && partial.isEmpty()) {
                partial = text;
                capture(&window, "quick-view-counting");
            }
        });
        QTest::keyClick(view, Qt::Key_Q, Qt::ControlModifier);
        QTRY_COMPARE(preview->toPlainText(), "Subfolders: 2\nFiles: 32\nTotal size: 3 200");
        QVERIFY2(partial.contains("Files: ") && partial.contains("Total size: "), qPrintable(partial));
        capture(&window, "quick-view-final");
        window.resize(880, 540);
        capture(&window, "quick-view-small");
        QTest::keyClick(view, Qt::Key_Down);
        QTRY_COMPARE(preview->toPlainText(), sample);
        QVERIFY(preview->extraSelections().isEmpty());
        QCOMPARE(preview->lineWrapMode(), QPlainTextEdit::WidgetWidth);
        QCOMPARE(preview->font().pointSizeF(), QFontDatabase::systemFont(QFontDatabase::FixedFont).pointSizeF());
#ifdef Q_OS_WIN
        if (QFontDatabase::hasFamily("Cascadia Mono")) {
            QCOMPARE(QFontInfo(preview->font()).family(), "Cascadia Mono");
            QCOMPARE(preview->font().variableAxisValue("wght"), 500.0f);
        }
#endif
        capture(&window, "quick-view-text-small");
        window.resize(1100, 640);
        capture(&window, "quick-view-text");
        QTest::keyClick(view, Qt::Key_Up);
        QTest::keyClick(view, Qt::Key_Down);
        QTRY_COMPARE(preview->toPlainText(), sample);
        QVERIFY(preview->extraSelections().isEmpty());
        QTest::keyClick(view, Qt::Key_Q, Qt::ControlModifier);
        QVERIFY(!preview->isVisible());

        bool stop = false;
        const auto canceled = scanDirectory(root.filePath("tree/branch"), [&] { return stop; }, ScanLinks::Skip,
                                            [&](const DirectoryStats &stats) { stop = stats.files > 0; });
        QVERIFY(stop);
        QVERIFY(canceled.files > 0 && canceled.files < 32);
        QCOMPARE(canceled.bytes, canceled.files * 100);
    }

    void queueWindow()
    {
        CommanderWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *queue = window.findChild<OperationQueue *>();
        QVERIFY(queue && queue->isWindow() && !queue->isVisible());
        QCOMPARE(queue->windowModality(), Qt::NonModal);
        auto *list = queue->findChild<QTreeWidget *>();
        QVERIFY(list);
        std::shared_ptr<OperationState> active;
        std::function<void()> finish;
        bool canceled = false;
        queue->submit(false, "Copy", "D:/Reports/Annual report.pdf", "E:/Backup", [&](auto state, auto done) {
            active = state;
            finish = done;
            state->cancel = [&] { canceled = true; };
            state->progress = "Copying files   Files 2 / 5   Annual report.pdf";
        });
        QVERIFY(!queue->isVisible());
        active->background = true;
        QTRY_VERIFY(queue->isVisible());
        QVERIFY(window.isEnabled());
        auto unexpected = [](auto, auto) { QFAIL("Cleared job started"); };
        queue->submit(true, "Move", "D:/Photos", "E:/Archive", unexpected);
        queue->submit(true, "Move to trash", "D:/Temp/old.txt", {}, unexpected);
        QCOMPARE(list->topLevelItemCount(), 3);
        QCOMPARE(list->topLevelItem(0)->text(0), "Running");
        QCOMPARE(list->topLevelItem(1)->text(0), "Waiting");
        QCOMPARE(list->topLevelItem(1)->text(1), "Move");
        QCOMPARE(list->topLevelItem(1)->text(3), "E:/Archive");
        auto click = [&](const QString &text) {
            for (auto *button : queue->findChildren<QPushButton *>()) {
                if (button->text() == text && button->isEnabled()) {
                    button->click();
                    return;
                }
            }
            QFAIL("Missing queue control");
        };
        QTest::qWait(50);
        capture(queue, "queue");
        click("Pause");
        QVERIFY(active->paused);
        QCOMPARE(list->topLevelItem(0)->text(0), "Paused");
        queue->resize(500, 220);
        QTest::qWait(50);
        capture(queue, "queue-small");
        queue->close();
        QTest::qWait(200);
        QVERIFY(!queue->isVisible() && queue->busy() && !canceled);
        for (auto *action : window.findChildren<QAction *>())
            if (action->text() == "Operations queue")
                action->trigger();
        QTRY_VERIFY(queue->isVisible());
        click("Resume");
        QVERIFY(!active->paused);
        click("Clear waiting");
        QCOMPARE(list->topLevelItemCount(), 1);
        click("Cancel current");
        QVERIFY(canceled);
        finish();
        QVERIFY(!queue->busy() && !queue->isVisible());
        QCOMPARE(list->topLevelItemCount(), 0);
    }

    void queueOrderAndPause()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkdir("out"));
        QFile file(root.filePath("item"));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("payload"), 7);
        file.close();
        QWidget owner;
        OperationQueue queue(&owner);
        std::shared_ptr<OperationState> active;
        QStringList order;
        for (const QString name : {QString("one"), QString("two")}) {
            queue.submit(true, "Copy", "item", name, [&, name](auto state, auto done) {
                if (!active) {
                    active = state;
                    active->paused = true;
                }
                order.append(name);
                startFileTransfer(&owner, {QFileInfo(file)}, root.path(), root.filePath("out"),
                                  name, TransferMode::Copy, [](const auto &r) { QVERIFY(r.failures.isEmpty()); }, done, state);
            });
        }
        QTest::qWait(180);
        QCOMPARE(order, QStringList{"one"});
        QVERIFY(!root.exists("out/one"));
        active->paused = false;
        QTRY_VERIFY(!queue.busy());
        QCOMPARE(order, QStringList({"one", "two"}));
        QVERIFY(root.exists("out/one") && root.exists("out/two"));
        bool finished = false;
        auto state = std::make_shared<OperationState>();
        state->paused = true;
        startFileRemoval(&owner, {QFileInfo(file)}, true, [](const auto &) {}, [&] { finished = true; }, state);
        state->cancel();
        QTRY_VERIFY(finished);
        QVERIFY(file.exists());
    }

#ifdef Q_OS_WIN
    void driveLabelsAndMnemonic()
    {
        DriveBar bar(nullptr);
        bar.show();
        const QString system = qEnvironmentVariable("SystemDrive").toUpper();
        QVERIFY(system.size() == 2);
        QToolButton *button = nullptr;
        for (auto *candidate : bar.findChildren<QToolButton *>())
            if (candidate->text().startsWith(system))
                button = candidate;
        QVERIFY(button);
        QTRY_VERIFY(button->text().startsWith(system + u' '));
        QString selected;
        connect(&bar, &DriveBar::driveRequested, this, [&](const QString &path) { selected = path; });
        QStringList labels;
        QTimer::singleShot(100, &bar, [&] {
            auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
            if (!menu)
                return;
            for (auto *action : menu->actions())
                labels.append(action->text());
            QTimer::singleShot(500, menu, &QMenu::close);
            QTest::keyClick(menu, Qt::Key(system.front().unicode()));
        });
        bar.showMenu();
        QVERIFY(labels.contains(u'&' + button->text()));
        QCOMPARE(selected, system + u'/');
    }

#endif

    void selectiveZip()
    {
        // Deflated text, an unsupported bzip2 member and a traversal path.
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QFile zip(temp.filePath("sample.zip"));
        QVERIFY(zip.open(QIODevice::WriteOnly));
        zip.write(QByteArray::fromBase64(
            "UEsDBBQAAAAIALaKkF2GphA2BwAAAAUAAAAQAAAAZm9sZGVyL2hlbGxvLnR4dMtIzcnJBwBQSwMELgAAAAwAtoqQXX"
            "McwJouAAAACgAAAA4AAAB1bnNlbGVjdGVkLmJpbkJaaDkxQVkmU1l8iShfAAAEgYAOBQ4AIAAxDAggaZqbSkQQ8Xck"
            "U4UJB8iShfBQSwMEFAAAAAAAtoqQXab96rUHAAAABwAAAAoAAAAuLi9vdXRzaWRlb3V0c2lkZVBLAQIUABQAAAAIAL"
            "aKkF2GphA2BwAAAAUAAAAQAAAAAAAAAAAAAACAAQAAAABmb2xkZXIvaGVsbG8udHh0UEsBAi4ALgAAAAwAtoqQXXMc"
            "wJouAAAACgAAAA4AAAAAAAAAAAAAAIABNQAAAHVuc2VsZWN0ZWQuYmluUEsBAhQAFAAAAAAAtoqQXab96rUHAAAABw"
            "AAAAoAAAAAAAAAAAAAAIABjwAAAC4uL291dHNpZGVQSwUGAAAAAAMAAwCyAAAAvgAAAAAA"));
        zip.close();
        const auto out = temp.filePath("out");
        QVERIFY(QDir().mkdir(out));
        userSettings().setValue("panes/left", temp.path());
        userSettings().setValue("panes/right", out);
        CommanderWindow window;
        window.show();
        window.focusActivePanel();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto *view = qobject_cast<QTreeView *>(QApplication::focusWidget());
        QVERIFY(view);
        auto *panel = qobject_cast<FilePanel *>(view->parentWidget());
        QVERIFY(panel);
        QTRY_COMPARE(panel->directory(), temp.path());
        panel->focusCreatedFolder(temp.path(), "sample.zip");
        QTRY_COMPARE(panel->currentItem().fileName(), QString("sample.zip"));
        QTest::keyClick(view, Qt::Key_Return);
        QVERIFY(panel->inArchive());
        QCOMPARE(view->model()->rowCount(view->rootIndex()), 3);
        QTRY_COMPARE(panel->findChild<QLabel *>("paneTotals")->text(),
                     "Files 0/1    Folders 0/1    Bytes 0 / 10    Unsafe names skipped: 1");
        QVERIFY(applyMask(view, Qt::Key_Plus, "*"));
        QCOMPARE(panel->markedItems().size(), 2);
        QTRY_COMPARE(panel->findChild<QLabel *>("paneTotals")->text(),
                     "Files 1/1    Folders 1/1    Bytes 10 / 10    Unsafe names skipped: 1");
        QTRY_VERIFY(window.isActiveWindow());
        QVERIFY(applyMask(view, Qt::Key_Minus, "folder"));
        QCOMPARE(panel->markedItems().size(), 1);
        QCOMPARE(panel->markedItems().first().fileName(), QString("unselected.bin"));
        QTRY_VERIFY(window.isActiveWindow());
        QVERIFY(applyMask(view, Qt::Key_Minus, "*"));
        QVERIFY(panel->markedItems().isEmpty());
        QTRY_VERIFY(window.isActiveWindow());
        QCOMPARE(userSettings().value("panes/left").toString(), temp.path());
        QTest::keyClick(view, Qt::Key_Down);
        QCOMPARE(panel->currentItem().fileName(), QString("folder"));
        QTRY_VERIFY(window.isActiveWindow());
        capture(&window, "archive");
        QTest::keyClick(view, Qt::Key_Return);
        window.resize(860, 480);
        QTest::keyClick(view, Qt::Key_Down);
        QCOMPARE(panel->currentItem().fileName(), QString("hello.txt"));
        capture(&window, "archive-small");
        for (auto *action : window.findChildren<QAction *>()) {
            if (action->text() == "F6 Move" || action->text() == "F7 New folder" || action->text() == "F8 Delete")
                QVERIFY(!action->isEnabled());
            QVERIFY(action->text() != "Browse ZIP...");
        }
        for (const auto key : {Qt::Key_Return, Qt::Key_F4, Qt::Key_C, Qt::Key_V}) {
            QTRY_VERIFY(view->hasFocus());
            QString message;
            QTimer poll;
            connect(&poll, &QTimer::timeout, &poll, [&] {
                if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                    message = box->text();
                    capture(box, "archive-notice");
                    box->accept();
                }
            });
            poll.start(25);
            QTest::keyClick(view, key, key == Qt::Key_C || key == Qt::Key_V ? Qt::ControlModifier : Qt::NoModifier);
            QCOMPARE(message, "Launching, editing and clipboard operations are unavailable inside ZIP archives. Press F5 to extract files.");
        }
        QTRY_VERIFY(view->hasFocus());
        QTest::keyClick(view, Qt::Key_Backspace);
        QCOMPARE(panel->currentItem().fileName(), QString("folder"));
        QTRY_VERIFY(window.isActiveWindow());
        auto *queue = window.findChild<OperationQueue *>();
        QVERIFY(queue);
        std::function<void()> release;
        queue->submit(true, "Copy", "item", out, [&](auto, auto done) { release = done; });
        // Keep the F5 shortcut in the archive pane while the placeholder job runs.
        queue->hide();
        QTRY_VERIFY(view->hasFocus());
        QString requested;
        QTimer::singleShot(100, &window, [&] {
            auto *prompt = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            if (prompt) {
                requested = QDir::fromNativeSeparators(prompt->textValue());
                QTest::keyClick(prompt, Qt::Key_F2);
            }
        });
        QTest::keyClick(view, Qt::Key_F5);
        QCOMPARE(requested, out + "/folder");
        auto *jobs = queue->findChild<QTreeWidget *>();
        QVERIFY(jobs);
        QCOMPARE(jobs->topLevelItemCount(), 2);
        QCOMPARE(jobs->topLevelItem(1)->text(1), "Extract");
        QCOMPARE(QDir::fromNativeSeparators(jobs->topLevelItem(1)->text(3)), requested);
        QFile result(temp.filePath("out/folder/hello.txt"));
        QVERIFY(!result.exists());
        QTest::keyClick(view, Qt::Key_Backspace);
        QVERIFY(!panel->temporaryView());
        release();
        QTRY_VERIFY(!queue->busy());
        QTRY_VERIFY(result.exists());
        QVERIFY(result.open(QIODevice::ReadOnly));
        QCOMPARE(result.readAll(), QByteArray("hello"));
        QVERIFY(!QFile::exists(temp.filePath("out/unselected.bin")));
        QCOMPARE(panel->currentItem().fileName(), QString("sample.zip"));
        QTest::keyClick(view, Qt::Key_Return);
        QVERIFY(panel->inArchive());
        window.close();
        CommanderWindow restored;
        const auto panes = restored.findChildren<FilePanel *>();
        QTRY_VERIFY(std::any_of(panes.begin(), panes.end(), [&](auto *p) {
            return p->directory() == temp.path() && !p->temporaryView();
        }));
        userSettings().clear();
    }

    void directZipTransfer()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QDir root(temp.path());
        QVERIFY(root.mkdir("out"));
        QFile zip(root.filePath("direct.zip"));
        QVERIFY(zip.open(QIODevice::WriteOnly));
        // Deflated nested file, empty folder, zero-length file, second selection and an unselected file.
        const QByteArray bytes = QByteArray::fromBase64(
            "UEsDBBQAAAAIAJNTkl2+05DQkQAAAAAAAgANAAAAZGlyL3N1Yi9sYXJnZe3BMQEAAADCoJ7rH8TDGkABAAAAAAAAAAAAAAAAAAAA"
            "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
            "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA3ABQSwMEFAAAAAgAk1OSXQAAAAACAAAAAAAAAAoAAABkaXIvZW1w"
            "dHkvAwBQSwMEFAAAAAgAk1OSXQAAAAACAAAAAAAAAAgAAABkaXIvemVybwMAUEsDBBQAAAAIAJNTkl2gqdtKBgAAAAQAAAAGAAAA"
            "c2Vjb25ky0ksLgEAUEsDBBQAAAAIAJNTkl1OQdTWCQAAAAcAAAAFAAAAb3RoZXLLTM/LL0pNAQBQSwECFAMUAAAACACTU5JdvtOQ"
            "0JEAAAAAAAIADQAAAAAAAAAAAAAAgAEAAAAAZGlyL3N1Yi9sYXJnZVBLAQIUAxQAAAAIAJNTkl0AAAAAAgAAAAAAAAAKAAAAAAAA"
            "AAAAEAD9QbwAAABkaXIvZW1wdHkvUEsBAhQDFAAAAAgAk1OSXQAAAAACAAAAAAAAAAgAAAAAAAAAAAAAAIAB5gAAAGRpci96ZXJv"
            "UEsBAhQDFAAAAAgAk1OSXaCp20oGAAAABAAAAAYAAAAAAAAAAAAAAIABDgEAAHNlY29uZFBLAQIUAxQAAAAIAJNTkl1OQdTWCQAA"
            "AAcAAAAFAAAAAAAAAAAAAACAATgBAABvdGhlclBLBQYAAAAABQAFABABAABkAQAAAAA=");
        QCOMPARE(zip.write(bytes), bytes.size());
        zip.close();
        auto browser = ZipBrowser::open(nullptr, zip.fileName());
        QVERIFY(browser);
        auto archive = browser->source();
        const QList<QFileInfo> items{QFileInfo("dir"), QFileInfo("second")};
        QWidget owner;
        owner.show();
        FileConflicts conflicts(&owner, "Extract");
        FileOperations::TransferProgress progress;
        const auto copy = [&](bool cancel) {
            return QtConcurrent::run([&, cancel] {
                return FileOperations::runTransfer(items, root.path(), root.filePath("out"), {}, TransferMode::Copy,
                    progress, conflicts, [&] { return cancel && progress.snapshot().transferredBytes > 0; }, &archive);
            });
        };
        auto full = copy(false);
        QTRY_VERIFY(full.isFinished());
        QVERIFY(full.result().validDestination);
        QVERIFY(full.result().failures.isEmpty());
        const auto final = progress.snapshot();
        QCOMPARE(final.totalFiles, 3);
        QCOMPARE(final.completedFiles, 3);
        QCOMPARE(final.totalBytes, 131076);
        QCOMPARE(final.transferredBytes, final.totalBytes);
        QCOMPARE(final.completedBytes, final.totalBytes);
        QVERIFY(QFileInfo(root.filePath("out/dir/empty")).isDir());
        QVERIFY(root.exists("out/dir/zero"));
        QVERIFY(!root.exists("out/other"));
        QFile large(root.filePath("out/dir/sub/large"));
        QVERIFY(large.open(QIODevice::ReadOnly));
        QCOMPARE(large.readAll(), QByteArray(131072, 'Z'));
        large.close();
        QVERIFY(large.open(QIODevice::WriteOnly));
        QCOMPARE(large.write("preserve"), 8);
        large.close();
        QVERIFY(root.remove("out/second"));

        QStringList answers{"Overwrite"};
        QTimer timer;
        answerOperation(timer, answers);
        progress.update([](auto &p) { p = {}; });
        auto partial = copy(true);
        QTRY_VERIFY(partial.isFinished());
        QVERIFY(answers.isEmpty());
        QVERIFY(progress.snapshot().transferredBytes > 0);
        QVERIFY(progress.snapshot().transferredBytes < 131072);
        QCOMPARE(progress.snapshot().completedFiles, 0);
        QVERIFY(!root.exists("out/second"));
        QVERIFY(!large.exists());
        QVERIFY(root.exists("out/dir/zero"));

        // Hold the transfer at the second selection's conflict to inspect the real copy dialog.
        QVERIFY(root.mkdir("progress"));
        QVERIFY(QFile(root.filePath("progress/second")).open(QIODevice::WriteOnly));
        auto state = std::make_shared<OperationState>();
        state->paused = true;
        bool done = false;
        startFileTransfer(&owner, items, root.path(), root.filePath("progress"), {}, TransferMode::Copy,
                          [](const auto &r) { QVERIFY(r.failures.isEmpty()); }, [&] { done = true; },
                          state, std::make_shared<ZipSource>(archive));
        QTRY_VERIFY(QApplication::activeModalWidget());
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        QCOMPARE(dialog->findChildren<QProgressBar *>().size(), 2);
        state->paused = false;
        QTRY_VERIFY(state->progress.contains("2 / 3"));
        QStringList labels;
        for (auto *label : dialog->findChildren<QLabel *>())
            labels.append(label->text());
        QVERIFY(labels.join(" ").contains("131 072 / 131 076 bytes"));
        QVERIFY(labels.join(" ").contains("MB/s"));
        capture(dialog, "zip-progress");
        dialog->resize(425, dialog->height());
        capture(dialog, "zip-progress-small");
        answers = {"Overwrite"};
        QTRY_VERIFY(done);
        QVERIFY(answers.isEmpty());
        QCOMPARE(QFileInfo(root.filePath("progress/second")).size(), 4);

        // The queued directory entry no longer agrees with the archive.
        QVERIFY(large.open(QIODevice::WriteOnly));
        large.close();
        archive.members.first().crc ^= 1;
        answers = {"Overwrite", "Abort"};
        progress.update([](auto &p) { p = {}; });
        auto changed = copy(false);
        QTRY_VERIFY(changed.isFinished());
        QVERIFY(answers.isEmpty());
        QCOMPARE(changed.result().failures.size(), 1);
        QVERIFY(!large.exists());
    }

    void nativeZip()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QFile zip(temp.filePath(QStringLiteral("тест.zip")));
        const auto data = QByteArray::fromBase64(
            "UEsDBBQAAAAAAIm+kF0AAAAAAAAAAAAAAAAGAAAAZW1wdHkvUEsDBBQAAAgAAIm+kF0L+UNWBgAAAAYAAAAJAAAAY2Fm"
            "w6kudHh0c3RvcmVkUEsDBBQAAAAAAIm+kF0AAAAAAAAAAAAAAAAEAAAAemVyb1BLAQIUABQAAAAAAIm+kF0AAAAAAAAA"
            "AAAAAAAGAAAAAAAAAAAAEAD9QQAAAABlbXB0eS9QSwECFAAUAAAIAACJvpBdC/lDVgYAAAAGAAAACQAAAAAAAAAAAAAA"
            "gAEkAAAAY2Fmw6kudHh0UEsBAhQAFAAAAAAAib6QXQAAAAAAAAAAAAAAAAQAAAAAAAAAAAAAAIABUQAAAHplcm9QSwUG"
            "AAAAAAMAAwCdAAAAcwAAAAAA");
        QVERIFY(zip.open(QIODevice::WriteOnly));
        QCOMPARE(zip.write(data), data.size());
        zip.close();
        auto browser = ZipBrowser::open(nullptr, zip.fileName());
        QVERIFY(browser);
        QCOMPARE(browser->children().size(), 3);
        QList<QFileInfo> files{QFileInfo("empty"), QFileInfo(QStringLiteral("café.txt")), QFileInfo("zero")};
        QDir root(temp.path());
        QWidget owner;
        FileConflicts conflicts(&owner, "Extract");
        FileOperations::TransferProgress progress;
        const auto archive = browser->source();
        auto result = QtConcurrent::run([&] {
            return FileOperations::runTransfer(files, root.path(), root.path(), {}, TransferMode::Copy, progress,
                                               conflicts, [] { return false; }, &archive);
        });
        QTRY_VERIFY(result.isFinished());
        QVERIFY(result.result().failures.isEmpty());
        QVERIFY(QFileInfo(root.filePath("empty")).isDir());
        QVERIFY(root.exists("zero"));
        QCOMPARE(QFileInfo(root.filePath("zero")).size(), 0);
        QFile stored(root.filePath(QStringLiteral("café.txt")));
        QVERIFY(stored.open(QIODevice::ReadOnly));
        QCOMPARE(stored.readAll(), QByteArray("stored"));

        std::atomic_bool cancel{false};
        QList<ZipMember> entries;
        QVERIFY(listZip(zip.fileName(), entries, cancel).isEmpty());
        QCOMPARE(entries.size(), 3);
        const auto original = entries.at(1);
        const auto extract = [&](const ZipMember &member) {
            ZipReader reader(zip.fileName(), [&] { return cancel.load(); });
            const auto error = reader.open();
            return error.isEmpty() ? reader.extract(member, temp.filePath("1")) : error;
        };
        cancel = true;
        QVERIFY(!extract(original).isEmpty());
        cancel = false;
        auto changed = original;
        changed.crc ^= 1;
        QVERIFY(!extract(changed).isEmpty());
        QVERIFY(!QFileInfo::exists(temp.filePath("1")));
        QVERIFY(zip.open(QIODevice::ReadWrite));
        QVERIFY(zip.seek(data.indexOf("stored")));
        QCOMPARE(zip.write("broken"), 6);
        zip.close();
        QVERIFY(!extract(original).isEmpty());
        QVERIFY(!root.exists("1"));
        QVERIFY(zip.open(QIODevice::WriteOnly));
        QCOMPARE(zip.write("truncated"), 9);
        zip.close();
        entries.clear();
        QVERIFY(!listZip(zip.fileName(), entries, cancel).isEmpty());
    }

    void archivePaths()
    {
        QVERIFY(safeArchivePath("folder/file.txt"));
        for (const QString path : {"../escape", "a/../b", "a//b", "/absolute", "C:/file", "x:stream", "a\\b"})
            QVERIFY(!safeArchivePath(path));
    }

    void batchRename()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        QFile a(temp.filePath("alpha.txt")), b(temp.filePath("beta.txt"));
        QVERIFY(a.open(QIODevice::WriteOnly));
        QVERIFY(b.open(QIODevice::WriteOnly));
        QCOMPARE(a.write("first"), 5);
        QCOMPARE(b.write("second"), 6);
        a.close();
        b.close();
        const QList<QFileInfo> items{QFileInfo(a), QFileInfo(b)};
        RenamePattern pattern;
        pattern.name = "[N1-3]-[C]";
        pattern.digits = 3;
        QCOMPARE(pattern.expand(items.first(), 1), QString("alp-002.txt"));
        QVERIFY(!applyNames(items, {"same", "same"}).isEmpty());
        QVERIFY(!applyNames(items, {"../outside", "new"}).isEmpty());
        QVERIFY(!applyNames({items.first()}, {"beta.txt"}).isEmpty());
        int checks = 0;
        applyNames(items, {"a", "b"}, [&] { return ++checks == 4; });
        QVERIFY(a.exists() && b.exists());
        QVERIFY(QDir(temp.path()).mkdir("sub"));
        QFile nested(temp.filePath("sub/alpha.txt"));
        QVERIFY(nested.open(QIODevice::WriteOnly));
        nested.close();
        const QFileInfoList mixed{items.first(), QFileInfo(nested)};
        QVERIFY(!applyNames(mixed, {"beta.txt", "fresh.txt"}).isEmpty());
        checks = 0;
        applyNames(mixed, {"fresh.txt", "fresh.txt"}, [&] { return ++checks == 6; });
        QVERIFY(a.exists() && nested.exists());
        QVERIFY(!QFile::exists(temp.filePath("sub/fresh.txt")));
        QVERIFY(applyNames(items, {"beta.txt", "alpha.txt"}).isEmpty());
        QVERIFY(a.open(QIODevice::ReadOnly));
        QCOMPARE(a.readAll(), QByteArray("second"));
    }

    void restoreNormalSize()
    {
        CommanderWindow window;
        window.resize(910, 580);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        window.showMaximized();
        QTRY_VERIFY(window.isMaximized());
        window.close();
        CommanderWindow restored;
        QVERIFY(!restored.isMaximized());
        QCOMPARE(restored.size(), QSize(910, 580));
    }
};

QTEST_MAIN(CommanderTests)
#include "CommanderTests.moc"
