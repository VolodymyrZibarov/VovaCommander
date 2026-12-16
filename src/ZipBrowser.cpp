#include "ZipBrowser.h"

#include "FileNames.h"
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <QDir>
#include <QFile>
#include <QEventLoop>
#include <QMessageBox>
#include <QProgressDialog>
#include <QTemporaryDir>
#include <QTimer>

bool safeArchivePath(const QString &path)
{
    if (path.contains(u'\\') || path.contains(u':') || path.count(u'/') > 128)
        return false;
    for (const auto &part : path.split(u'/'))
        if (!validName(part))
            return false;
    return true;
}

namespace {

template<typename Work>
bool runZip(QWidget *owner, const QString &message, Work work)
{
    QProgressDialog progress(message, QStringLiteral("Cancel"), 0, 0, owner);
    progress.setWindowModality(Qt::WindowModal);
    QEventLoop loop;
    std::atomic_bool canceled{false};
    QFutureWatcher<QString> watcher;
    QObject::connect(&progress, &QProgressDialog::canceled, &loop, [&] { canceled = true; });
    QObject::connect(&watcher, &QFutureWatcher<QString>::finished, &loop, &QEventLoop::quit);
    watcher.setFuture(QtConcurrent::run([&] { return work(canceled); }));

    // A quick operation should leave keyboard focus in the pane.
    QTimer delay;
    delay.setSingleShot(true);
    QObject::connect(&delay, &QTimer::timeout, &loop, &QEventLoop::quit);
    delay.start(1000);
    if (!watcher.isFinished())
        loop.exec(QEventLoop::ExcludeUserInputEvents);
    if (!watcher.isFinished()) {
        progress.show();
        if (!watcher.isFinished())
            loop.exec();
    }
    watcher.waitForFinished();
    progress.hide();
    if (canceled)
        return false;
    if (const auto error = watcher.result(); !error.isEmpty()) {
        QMessageBox::warning(owner, QStringLiteral("Browse ZIP"), error);
        return false;
    }
    return true;
}

}

std::unique_ptr<ZipBrowser> ZipBrowser::open(QWidget *owner, const QString &path)
{
    auto archive = std::make_unique<ZipBrowser>();
    archive->archive_ = path;
    if (!runZip(owner, QStringLiteral("Reading archive directory..."), [&](const auto &cancel) {
            return listZip(path, archive->members_, cancel);
        }))
        return {};
    archive->skipped_ = archive->members_.removeIf([](const ZipMember &member) {
        return !safeArchivePath(member.path);
    });
    return archive;
}

QString ZipBrowser::up()
{
    prefix_.chop(1);
    const auto name = prefix_.section(u'/', -1);
    prefix_.chop(name.size());
    return name;
}

QList<ZipBrowser::Entry> ZipBrowser::children() const
{
    QList<Entry> result;
    QSet<QString> seen;
    for (const auto &member : members_) {
        if (!member.path.startsWith(prefix_))
            continue;
        const auto relative = member.path.mid(prefix_.size());
        const auto name = relative.section(u'/', 0, 0);
        if (seen.contains(name))
            continue;
        seen.insert(name);
        const bool folder = member.directory || relative.contains(u'/');
        result.append({name, folder, folder ? 0 : member.size});
    }
    return result;
}

std::shared_ptr<QTemporaryDir> ZipBrowser::extract(QWidget *owner, QList<QFileInfo> &items) const
{
    QSet<QString> selected;
    for (const auto &item : std::as_const(items))
        selected.insert(item.fileName());
    auto stage = std::make_shared<QTemporaryDir>();
    QDir root(stage->path());
    if (!stage->isValid() || !root.mkdir("files") || !root.mkdir("tree")) {
        QMessageBox::warning(owner, QStringLiteral("Extract"), QStringLiteral("Cannot create temporary storage."));
        return {};
    }
    QDir treeRoot(root.filePath("tree"));
    QList<ZipMember> files;
    for (const auto &member : members_) {
        if (!member.path.startsWith(prefix_))
            continue;
        const QString relative = member.path.mid(prefix_.size());
        if (!selected.contains(relative.section(u'/', 0, 0)))
            continue;
        const QString parent = member.directory ? relative : QFileInfo(relative).path();
        if (!treeRoot.mkpath(parent)) {
            QMessageBox::warning(owner, QStringLiteral("Extract"), QStringLiteral("Cannot create %1").arg(parent));
            return {};
        }
        if (!member.directory)
            files.append(member);
    }
    const auto storage = root.filePath("files");
    if (!files.isEmpty() && !runZip(owner, QStringLiteral("Extracting selected files..."), [&](const auto &cancel) {
            return extractZip(archive_, files, storage, cancel);
        }))
        return {};
    for (const auto &file : files) {
        const auto relative = file.path.mid(prefix_.size());
        if (!QFile::rename(QDir(storage).filePath(QString::number(file.index)), treeRoot.filePath(relative))) {
            QMessageBox::warning(owner, QStringLiteral("Extract"),
                                 QStringLiteral("Duplicate or unusable archive path: %1").arg(file.path));
            return {};
        }
    }
    items = treeRoot.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
    return items.isEmpty() ? nullptr : stage;
}
