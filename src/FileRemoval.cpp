#include "FileOperations_p.h"
#include "FileConflicts.h"
#include "FileNames.h"
#include "UserSettings.h"

#include <QDateTime>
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
    bool incomplete = false;
};

QString collectRemoval(const QFileInfo &item, RemovalEntry &entry, FileConflicts &conflicts,
                       const CancellationCheck &canceled, bool skipUnwanted)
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
    std::filesystem::directory_iterator child;
    if (!conflicts.runWithRetry(entry.path, canceled, [&] {
            child = std::filesystem::directory_iterator(item.filesystemAbsoluteFilePath(), error);
            return error ? QString::fromLocal8Bit(error.message()) : QString();
        })) {
        entry.incomplete = true;
        return {};
    }
    const std::filesystem::directory_iterator end;
    for (; !error && child != end && !canceled(); child.increment(error)) {
        if (skipUnwanted && isUnwantedSystemEntry(QFileInfo(child->path()).fileName()))
            continue;
        RemovalEntry next;
        const QString failure = collectRemoval(QFileInfo(child->path()), next, conflicts, canceled, skipUnwanted);
        if (!failure.isEmpty()) {
            conflicts.fail(next.path, failure, canceled);
            entry.incomplete = true;
            continue;
        }
        entry.incomplete |= next.incomplete;
        entry.files += next.files;
        entry.bytes += next.bytes;
        entry.children.append(std::move(next));
    }
    if (error)
        return QStringLiteral("Cannot read folder “%1” — %2").arg(item.filePath(), QString::fromLocal8Bit(error.message()));
    return {};
}

QString removeEntry(const RemovalEntry &entry, const QString &parent, bool permanently,
                    TransferProgress &progress, FileConflicts &conflicts, const CancellationCheck &canceled)
{
    if (canceled())
        return {};
    const QFileInfo item(entry.path);
    const bool isLink = item.isSymLink() || item.isJunction();
    if (isLink != entry.link || (!isLink && (!item.exists() || item.isDir() != entry.directory))
        || QFileInfo(item.absolutePath()).canonicalFilePath() != parent) {
        return QStringLiteral("“%1” changed after the removal was planned.").arg(item.fileName());
    }
    // Trash acts on a whole tree. Never include a child skipped during planning.
    if (!permanently && entry.incomplete)
        return {};
    if (permanently && entry.directory) {
        const QString folder = item.canonicalFilePath();
        if (folder.isEmpty())
            return QStringLiteral("Cannot open “%1”.").arg(item.fileName());
        const auto before = conflicts.failures().size();
        for (const RemovalEntry &child : entry.children) {
            if (canceled())
                return {};
            const QString error = removeEntry(child, folder, true, progress, conflicts, canceled);
            if (!error.isEmpty())
                conflicts.fail(child.path, error, canceled);
        }
        if (entry.incomplete || conflicts.failures().size() != before)
            return {};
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
    const auto modified = item.lastModified();
    bool skipped = false;
#ifdef Q_OS_WIN
    bool approved = false;
#endif
    const bool removed = conflicts.runWithRetry(entry.path, canceled, [&]() -> QString {
        const QFileInfo current(entry.path);
        if ((current.isSymLink() || current.isJunction()) != isLink
            || (!isLink && (!current.exists() || current.isDir() != entry.directory))
            || current.absoluteDir().canonicalPath() != parent
            || (!entry.directory && !isLink && (current.size() != bytes || current.lastModified() != modified)))
            return QStringLiteral("The item changed after the removal was planned.");
        QFile file(entry.path);
#ifdef Q_OS_WIN
        if (!entry.directory && !isLink && isReadOnlyFile(entry.path)) {
            const auto conflict = permanently ? ReadOnlyConflict::Delete : ReadOnlyConflict::Trash;
            if (!approved)
                approved = conflicts.confirmReadOnly(entry.path, conflict, canceled);
            if (!approved || canceled()) {
                if (!canceled()) {
                    skipped = true;
                    conflicts.recordFailure(entry.path, QStringLiteral("Read-only file"));
                }
                return {};
            }
            // Trash can preserve the flag. Only clear it if Windows refuses the move.
            if (!permanently && file.moveToTrash())
                return {};
            bool success = false;
            const auto error = withReadOnlyCleared(entry.path, [&] {
                success = permanently ? file.remove() : file.moveToTrash();
                return success;
            });
            if (!error.isEmpty() || success)
                return error;
            return QStringLiteral("The file is read-only. %1").arg(file.errorString());
        }
#endif
        if (permanently) {
            bool removeDirectory = entry.directory;
#ifdef Q_OS_WIN
            removeDirectory |= current.isJunction() || (current.isSymbolicLink() && current.isDir());
#endif
            if (removeDirectory)
                return QDir().rmdir(entry.path) ? QString()
                    : QStringLiteral("Cannot remove folder. Check permissions and remaining contents.");
            if (file.remove())
                return {};
        } else if (file.moveToTrash()) {
            return {};
        }
        return file.errorString();
    }) && !skipped;
    if (removed && progress.trackRemovals)
        progress.completeItem(entry.path);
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
    return {};
}

} // namespace

QStringList runRemoval(const QList<QFileInfo> &items, bool permanently, TransferProgress &progress,
                       FileConflicts &conflicts, const CancellationCheck &cancelRequested)
{
    const CancellationCheck canceled = [&] { return cancelRequested() || conflicts.aborted(); };
    const bool skipUnwanted = skipUnwantedSystemFilesEnabled();
    QList<RemovalEntry> plans;
    qint64 totalFiles = 0;
    qint64 totalBytes = 0;
    const QString parent = QFileInfo(items.constFirst().absolutePath()).canonicalFilePath();
    for (QFileInfo item : items) {
        if (canceled())
            return conflicts.failures();
        item.refresh();
        RemovalEntry entry;
        const QString error = collectRemoval(item, entry, conflicts, canceled, skipUnwanted);
        if (!error.isEmpty()) {
            conflicts.fail(entry.path, error, canceled);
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
        const QString error = removeEntry(entry, parent, permanently, progress, conflicts, canceled);
        if (!error.isEmpty())
            conflicts.fail(entry.path, error, canceled);
    }
    return conflicts.failures();
}

} // namespace FileOperations
