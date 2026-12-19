#include "ZipBrowser.h"

#include "FileNames.h"
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <QEventLoop>
#include <QMessageBox>
#include <QProgressDialog>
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
