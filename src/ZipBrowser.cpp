#include "ZipBrowser.h"

#include "FileNames.h"
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QEventLoop>
#include <QMessageBox>
#include <QProcess>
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

bool readZip(QWidget *owner, const QStringList &arguments, const QByteArray &selection, QByteArray &output)
{
    QProcess process;
    QProgressDialog progress(selection.isEmpty() ? QStringLiteral("Reading archive directory...")
                                                 : QStringLiteral("Extracting selected files..."),
                             QStringLiteral("Cancel"), 0, 0, owner);
    progress.setMinimumDuration(1000);
    progress.setWindowModality(Qt::WindowModal);
    QEventLoop loop;
    QObject::connect(&progress, &QProgressDialog::canceled, &process, &QProcess::kill);
    QObject::connect(&process, &QProcess::finished, &loop, &QEventLoop::quit);
    QObject::connect(&process, &QProcess::errorOccurred, &loop, [&](auto error) {
        if (error == QProcess::FailedToStart)
            loop.quit();
    });
    process.start(QCoreApplication::applicationDirPath() + QStringLiteral("/ZipReader.exe"), arguments);
    if (process.state() != QProcess::NotRunning) {
        process.write(selection);
        process.closeWriteChannel();
        // Keep the pane stable while the reader starts. A fast listing never
        // takes focus away from the file list.
        QTimer delay;
        delay.setSingleShot(true);
        QObject::connect(&delay, &QTimer::timeout, &loop, &QEventLoop::quit);
        delay.start(1000);
        if (process.state() != QProcess::NotRunning)
            loop.exec(QEventLoop::ExcludeUserInputEvents);
        if (process.state() != QProcess::NotRunning) {
            progress.show();
            if (process.state() != QProcess::NotRunning)
                loop.exec();
        }
    }
    const bool canceled = progress.wasCanceled();
    progress.hide();
    if (canceled)
        return false;
    if (process.error() == QProcess::FailedToStart || process.exitStatus() != QProcess::NormalExit || process.exitCode()) {
        const auto error = QString::fromUtf8(process.readAllStandardError()).trimmed();
        QMessageBox::warning(owner, QStringLiteral("Browse ZIP"), error.isEmpty() ? process.errorString() : error);
        return false;
    }
    output = process.readAllStandardOutput();
    return true;
}

}

std::unique_ptr<ZipBrowser> ZipBrowser::open(QWidget *owner, const QString &path)
{
    QByteArray listing;
    if (!readZip(owner, {path}, {}, listing))
        return {};
    auto archive = std::make_unique<ZipBrowser>();
    archive->archive_ = path;
    int skipped = 0;
    for (const auto &line : listing.split('\n')) {
        const auto record = line.trimmed();
        if (record.isEmpty())
            continue;
        const auto fields = record.split('\t');
        if (fields.size() != 3 || fields[0] != QByteArray::number(fields[0].toInt())) {
            ++skipped;
            continue;
        }
        QString memberPath = QString::fromUtf8(QByteArray::fromBase64(fields[2]));
        const bool folder = memberPath.endsWith(u'/');
        if (folder)
            memberPath.chop(1);
        if (!safeArchivePath(memberPath)) {
            ++skipped;
            continue;
        }
        archive->members_.append({memberPath, record, folder, fields[1].toLongLong()});
    }
    archive->skipped_ = skipped;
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
    QByteArray request;
    QList<Member> files;
    for (auto member : members_) {
        if (!member.path.startsWith(prefix_))
            continue;
        member.path.remove(0, prefix_.size());
        if (!selected.contains(member.path.section(u'/', 0, 0)))
            continue;
        const auto parent = member.directory ? member.path : member.path.left(qMax<qsizetype>(0, member.path.lastIndexOf(u'/')));
        if (!parent.isEmpty() && !treeRoot.mkpath(parent)) {
            QMessageBox::warning(owner, QStringLiteral("Extract"), QStringLiteral("Cannot create %1").arg(parent));
            return {};
        }
        if (!member.directory) {
            files.append(member);
            request += member.record + '\n';
        }
    }
    QByteArray output;
    if (!request.isEmpty() && !readZip(owner, {archive_, root.filePath("files")}, request, output))
        return {};
    for (const auto &file : files) {
        const QString index = QString::fromLatin1(file.record.split('\t').first());
        if (!QFile::rename(root.filePath("files/" + index), treeRoot.filePath(file.path))) {
            QMessageBox::warning(owner, QStringLiteral("Extract"),
                                 QStringLiteral("Duplicate or unusable archive path: %1").arg(file.path));
            return {};
        }
    }
    items = treeRoot.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
    return items.isEmpty() ? nullptr : stage;
}
