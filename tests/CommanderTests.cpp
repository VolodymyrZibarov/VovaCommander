#include "CommanderWindow.h"
#include "DirectoryScan.h"
#include "DriveBar.h"
#include "FilePanel.h"
#include "FileTransfer.h"
#include "OperationQueue.h"
#include "MultiRename.h"
#include "UserSettings.h"
#include "ZipBrowser.h"

#include <QDialog>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QMenuBar>
#include <QDir>
#include <QFile>
#include <QMenu>
#include <QToolButton>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeView>
#include <QTreeWidget>
#include <QTimer>

class CommanderTests : public QObject
{
    Q_OBJECT
    QTemporaryDir settings_;

    static void capture(QWidget *widget, const QString &name)
    {
        const auto path = qEnvironmentVariable("COMMANDER_CAPTURE_DIR");
        if (!path.isEmpty())
            widget->grab().save(QDir(path).filePath(name + ".png"));
    }

private slots:
    void initTestCase()
    {
        QVERIFY(settings_.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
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
        QTRY_COMPARE(label->text(), "Files 0/1    Folders 0/2    Bytes 0/1 234");
        QTRY_COMPARE(other->text(), "Files 0/0    Folders 0/0    Bytes 0/0");
        QCoreApplication::processEvents();
        capture(&window, "totals");
        panel->focusCreatedFolder(root.path(), "report.txt");
        QTRY_COMPARE(panel->currentItem().fileName(), "report.txt");
        QTest::keyClick(view, Qt::Key_Space);
        QCOMPARE(label->text(), "Files 1/1    Folders 0/2    Bytes 1 234/1 234");
        panel->focusCreatedFolder(root.path(), "Documents");
        QTRY_COMPARE(panel->currentItem().fileName(), "Documents");
        QTest::keyClick(view, Qt::Key_Space);
        QTRY_COMPARE(label->text(), "Files 1/1    Folders 1/2    Bytes 1 239/1 239");
        window.resize(880, 540);
        capture(&window, "totals-small");
        view->selectionModel()->clearSelection();
        QCOMPARE(label->text(), "Files 0/1    Folders 0/2    Bytes 0/1 239");
        QVERIFY(file.remove());
        QTRY_COMPARE(label->text(), "Files 0/0    Folders 0/2    Bytes 0/5");
        QCOMPARE(other->text(), "Files 0/0    Folders 0/0    Bytes 0/0");
        window.close();
        userSettings().clear();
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
            QCOMPARE(file.write("match"), 5);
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
        const auto runSearch = [&](bool content) {
            QTimer poll;
            bool started = false;
            connect(&poll, &QTimer::timeout, [&] {
                auto *dialog = QApplication::activeModalWidget();
                if (!dialog)
                    return;
                auto *tree = dialog->findChild<QTreeWidget *>();
                if (!tree)
                    return;
                if (!started) {
                    started = true;
                    if (content) {
                        for (auto *edit : dialog->findChildren<QLineEdit *>())
                            if (edit->placeholderText().contains("UTF-8"))
                                edit->setText("match");
                    }
                    for (auto *button : dialog->findChildren<QPushButton *>())
                        if (button->text() == "Search")
                            button->click();
                    return;
                }
                if (tree->topLevelItemCount() != 3)
                    return;
                poll.stop();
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
                        return label->text().contains("Files checked: 3");
                    }));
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
        runSearch(false);
        QTRY_VERIFY(window.isActiveWindow());
        QTest::keyClick(view, Qt::Key_Backspace);
        QVERIFY(!panel->temporaryView());
        runSearch(true);
        QVERIFY(panel->temporaryView());
        QTRY_VERIFY(window.isActiveWindow());
        QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
        QCOMPARE(panel->markedItems().size(), 3);
        QTRY_COMPARE(panel->findChild<QLabel *>("paneTotals")->text(),
                     "Files 3/3    Folders 0/0    Bytes 15/15");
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
        QCOMPARE(panel->markedItems().size(), 1);
        QTRY_VERIFY(window.isActiveWindow());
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
        startFileTransfer(&owner, items, source, root.path(), "source", false, report, [] {});
        QTRY_VERIFY(done);
        QVERIFY(!result.failures.isEmpty());
        QVERIFY(!root.exists("source/tree/data"));
        done = false;
        startFileTransfer(&owner, items, source, root.filePath("destination"), {}, true, report, [] {});
        QTRY_VERIFY(done);
        QVERIFY(result.failures.isEmpty());
        QVERIFY(!root.exists("source/tree"));
        QVERIFY(root.exists("destination/tree/tree/empty"));
        const auto stats = scanDirectory(root.path(), [] { return false; });
        QCOMPARE(stats.files, 1);
        QCOMPARE(stats.bytes, 5);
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
            queue.submit(true, [&, name](auto state, auto done) {
                if (!active) {
                    active = state;
                    active->paused = true;
                }
                order.append(name);
                startFileTransfer(&owner, {QFileInfo(file)}, root.path(), root.filePath("out"),
                                  name, false, [](const auto &r) { QVERIFY(r.failures.isEmpty()); }, done, state);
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
                     "Files 0/1    Folders 0/1    Bytes 0/10    Unsafe names skipped: 1");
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
        auto files = panel->selectedItems();
        auto stage = panel->extractSelection(files);
        QVERIFY(stage);
        QCOMPARE(files.size(), 1);
        QCOMPARE(files.first().fileName(), QString("hello.txt"));
        QCOMPARE(files.first().size(), 5);
        QTest::keyClick(view, Qt::Key_Backspace);
        QCOMPARE(panel->currentItem().fileName(), QString("folder"));
        QTRY_VERIFY(window.isActiveWindow());
        QString requested;
        QTimer::singleShot(100, &window, [&] {
            auto *prompt = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
            if (prompt) {
                requested = QDir::fromNativeSeparators(prompt->textValue());
                prompt->accept();
            }
        });
        QTest::keyClick(view, Qt::Key_F5);
        QCOMPARE(requested, out + "/folder");
        QFile result(temp.filePath("out/folder/hello.txt"));
        QTRY_VERIFY(result.exists());
        QVERIFY(result.open(QIODevice::ReadOnly));
        QCOMPARE(result.readAll(), QByteArray("hello"));
        QVERIFY(!QFile::exists(temp.filePath("out/unselected.bin")));
        QTest::keyClick(view, Qt::Key_Backspace);
        QVERIFY(!panel->temporaryView());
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
        auto extracted = browser->extract(nullptr, files);
        QVERIFY(extracted);
        QCOMPARE(files.size(), 3);
        QDir root(extracted->filePath("tree"));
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
        cancel = true;
        QVERIFY(!extractZip(zip.fileName(), {original}, temp.path(), cancel).isEmpty());
        cancel = false;
        auto changed = original;
        changed.crc ^= 1;
        QVERIFY(!extractZip(zip.fileName(), {changed}, temp.path(), cancel).isEmpty());
        QVERIFY(!QFileInfo::exists(temp.filePath("1")));
        QVERIFY(zip.open(QIODevice::ReadWrite));
        QVERIFY(zip.seek(data.indexOf("stored")));
        QCOMPARE(zip.write("broken"), 6);
        zip.close();
        QVERIFY(!extractZip(zip.fileName(), {original}, temp.path(), cancel).isEmpty());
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
