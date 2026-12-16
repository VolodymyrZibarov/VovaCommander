#include "FileOperations_p.h"

#include <QDir>
#include <QFile>

#include <filesystem>

namespace FileOperations {
namespace {

struct RemovalEntry
{
    QString path;
    QList<RemovalEntry> children;
    qint64 files = 0;
    qint64 bytes = 0;
    bool directory = false;
    bool link = false;
};

QString collectRemoval(const QFileInfo &item, RemovalEntry &entry, const CancellationCheck &canceled)
{
    entry.path = item.absoluteFilePath();
    entry.link = item.isSymLink() || item.isJunction();
    if (!entry.link && !item.exists())
        return QStringLiteral("“%1” is no longer available.").arg(item.fileName());
    entry.directory = !entry.link && item.isDir();
    if (!entry.directory) {
        entry.files = 1;
        entry.bytes = !entry.link && item.isFile() ? item.size() : 0;
        return {};
    }

    std::error_code error;
    std::filesystem::directory_iterator child(item.filesystemAbsoluteFilePath(), error);
    const std::filesystem::directory_iterator end;
    for (; !error && child != end && !canceled(); child.increment(error)) {
        RemovalEntry next;
        const QString failure = collectRemoval(QFileInfo(child->path()), next, canceled);
        if (!failure.isEmpty())
            return failure;
        entry.files += next.files;
        entry.bytes += next.bytes;
        entry.children.append(std::move(next));
    }
    if (error)
        return QStringLiteral("Cannot read folder “%1” — %2").arg(item.filePath(), QString::fromLocal8Bit(error.message()));
    return {};
}

QString removeEntry(const RemovalEntry &entry, const QString &parent, bool permanently,
                    TransferProgress &progress, const CancellationCheck &canceled)
{
    if (canceled())
        return {};
    const QFileInfo item(entry.path);
    const bool isLink = item.isSymLink() || item.isJunction();
    if (isLink != entry.link || (!isLink && (!item.exists() || item.isDir() != entry.directory))
        || QFileInfo(item.absolutePath()).canonicalFilePath() != parent) {
        return QStringLiteral("“%1” changed after the removal was planned.").arg(item.fileName());
    }
    if (permanently && entry.directory) {
        const QString folder = item.canonicalFilePath();
        if (folder.isEmpty())
            return QStringLiteral("Cannot open “%1”.").arg(item.fileName());
        for (const RemovalEntry &child : entry.children) {
            if (canceled())
                return {};
            const QString error = removeEntry(child, folder, true, progress, canceled);
            if (!error.isEmpty())
                return error;
        }
    }
    if (canceled())
        return {};

    const qint64 files = permanently && entry.directory ? 0 : entry.files;
    const qint64 bytes = permanently && entry.directory ? 0 : entry.bytes;
    progress.update([&](Progress &state) {
        state.fileName = QDir::toNativeSeparators(entry.path);
        state.fileSize = bytes;
        state.fileBytes = 0;
        state.fileFinished = false;
        state.fileBusy = true;
    });
    QFile file(entry.path);
    bool removed;
    if (permanently) {
        bool removeDirectory = entry.directory;
#ifdef Q_OS_WIN
        removeDirectory |= item.isJunction() || (item.isSymbolicLink() && item.isDir());
#endif
        removed = removeDirectory ? QDir().rmdir(entry.path) : file.remove();
    } else {
        removed = file.moveToTrash();
    }
    progress.update([&](Progress &state) {
        state.fileBusy = false;
        state.fileFinished = removed;
        if (removed) {
            state.completedFiles += files;
            state.completedBytes += bytes;
            state.transferredBytes += bytes;
            state.fileBytes = bytes;
        }
    });
    if (!removed) {
        return permanently ? QStringLiteral("Cannot delete “%1”.").arg(item.filePath())
                           : QStringLiteral("%1 — %2").arg(item.fileName(), file.errorString());
    }
    return {};
}

} // namespace

QStringList runRemoval(const QList<QFileInfo> &items, bool permanently, TransferProgress &progress,
                       const CancellationCheck &canceled)
{
    QStringList failures;
    QList<RemovalEntry> plans;
    qint64 totalFiles = 0;
    qint64 totalBytes = 0;
    const QString parent = QFileInfo(items.constFirst().absolutePath()).canonicalFilePath();
    for (QFileInfo item : items) {
        if (canceled())
            return failures;
        item.refresh();
        RemovalEntry entry;
        const QString error = collectRemoval(item, entry, canceled);
        if (!error.isEmpty()) {
            failures.append(error);
            continue;
        }
        totalFiles += entry.files;
        totalBytes += entry.bytes;
        plans.append(std::move(entry));
    }
    progress.update([&](Progress &state) {
        state.totalFiles = totalFiles;
        state.totalBytes = totalBytes;
        state.preparing = false;
    });
    for (const RemovalEntry &entry : std::as_const(plans)) {
        if (canceled())
            break;
        const QString error = removeEntry(entry, parent, permanently, progress, canceled);
        if (!error.isEmpty())
            failures.append(error);
    }
    return failures;
}

} // namespace FileOperations
