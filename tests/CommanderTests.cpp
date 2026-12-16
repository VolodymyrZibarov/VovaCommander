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

private slots:
    void initTestCase()
    {
        QVERIFY(settings_.isValid());
        QStandardPaths::setTestModeEnabled(true);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings_.path());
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
        QWidget owner;
        OperationQueue queue(&owner);
        QTimer timer;
        bool visited = false;
        connect(&timer, &QTimer::timeout, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto *tree = dialog->findChild<QTreeWidget *>();
            if (!tree)
                return;
            timer.stop();
            tree->topLevelItem(0)->setSelected(true);
            visited = tree->topLevelItemCount() == 2;
            for (auto *button : dialog->findChildren<QPushButton *>()) {
                if (button->text() == "Extract selected") {
                    button->click();
                    return;
                }
            }
            dialog->reject();
        });
        timer.start(30);
        browseZip(&owner, QFileInfo(zip), temp.path(), &queue);
        QVERIFY(visited);
        QTRY_VERIFY(!queue.busy());
        QFile result(temp.filePath("folder/hello.txt"));
        QVERIFY(result.open(QIODevice::ReadOnly));
        QCOMPARE(result.readAll(), QByteArray("hello"));
        QVERIFY(!QFile::exists(temp.filePath("unselected.bin")));
    }
#endif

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
