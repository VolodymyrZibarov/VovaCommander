#include "FileOperations_p.h"

#include "FileConflicts.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <algorithm>
#include <filesystem>
#include <memory>

namespace FileOperations {
namespace {

struct Entry
{
    QString relativePath;
    qint64 size = 0;
    bool directory = false;
};

struct TransferItem
{
    QString name;
    QString source;
    QString destinationName;
    QList<Entry> entries;
    bool directory = false;
};

struct TransferContext
{
    TransferProgress &progress;
    FileConflicts &conflicts;
    const CancellationCheck &canceled;
    bool batch = false;
};

bool isRegularDirectory(const QFileInfo &item)
{
    return item.isDir() && !item.isSymLink() && !item.isJunction();
}

RenameAttempt placeByRename(const QString &source, const FileTarget &target)
{
    QString backup;
    if (target.action == FileConflictAction::RenameExisting && hasFileSystemEntry(target.path)) {
        if (QFileInfo(target.path).isDir())
            return {RenameStatus::Failed, QStringLiteral("The destination name belongs to a folder.")};
        backup = availableFileName(target.path);
        const RenameAttempt rename = tryDirectRename(target.path, backup);
        if (rename.status != RenameStatus::Renamed)
            return {RenameStatus::Failed, QStringLiteral("Cannot rename the existing destination file. %1").arg(rename.error)};
    }
    const RenameAttempt rename = tryDirectRename(source, target.path, target.action == FileConflictAction::Overwrite);
    if (rename.status != RenameStatus::Renamed && !backup.isEmpty()) {
        if (tryDirectRename(backup, target.path).status != RenameStatus::Renamed)
            return {RenameStatus::Failed, QStringLiteral("The original destination is preserved as “%1”.").arg(backup)};
    }
    return rename;
}

QString resolveDestination(const QString &source, const QString &destination, bool allowSource = false)
{
    const QString target = QFileInfo(destination).canonicalFilePath();
    if (target.isEmpty() || !QDir(target).exists()
        || (!allowSource && target == QFileInfo(source).canonicalFilePath())) {
        return {};
    }
    return target;
}

bool isWithinFolder(const QFileInfo &source, const QFileInfo &destination, const CancellationCheck &canceled)
{
    const auto folder = source.filesystemAbsoluteFilePath();
    for (auto parent = destination.filesystemAbsoluteFilePath(); !parent.empty() && !canceled();) {
        std::error_code error;
        if (folder == parent || std::filesystem::equivalent(folder, parent, error))
            return true;
        const auto next = parent.parent_path();
        if (next == parent)
            break;
        parent = next;
    }
    return false;
}

QString collectFolder(const QDir &root, const QFileInfo &folder, QList<Entry> &entries,
                      const CancellationCheck &canceled)
{
    if (canceled())
        return {};
    std::error_code error;
    std::filesystem::directory_iterator entry(folder.filesystemAbsoluteFilePath(), error);
    const std::filesystem::directory_iterator end;
    for (; !error && entry != end && !canceled(); entry.increment(error)) {
        const QFileInfo item(entry->path());
        const QString relativePath = root.relativeFilePath(item.absoluteFilePath());
        if (item.isSymLink() || item.isJunction())
            return QStringLiteral("Cannot copy linked item “%1”.").arg(item.filePath());
        if (item.isDir()) {
            entries.append({relativePath, 0, true});
            const QString failure = collectFolder(root, item, entries, canceled);
            if (!failure.isEmpty())
                return failure;
        } else if (item.isFile()) {
            entries.append({relativePath, item.size(), false});
        } else {
            return QStringLiteral("Cannot copy unsupported item “%1”.").arg(item.filePath());
        }
    }
    if (error)
        return QStringLiteral("Cannot read folder “%1” — %2").arg(folder.filePath(), QString::fromLocal8Bit(error.message()));
    return {};
}

QString collectItem(QFileInfo item, const QDir &destination, const QString &targetName, TransferItem &plan,
                    const CancellationCheck &canceled)
{
    item.refresh();
    plan.name = item.fileName();
    plan.destinationName = targetName.isEmpty() ? plan.name : targetName;
    if (item.isSymLink() || item.isJunction() || (!item.isFile() && !item.isDir())) {
        return QStringLiteral("Select a regular file or folder to copy.");
    }
    plan.directory = item.isDir();
    plan.source = item.absoluteFilePath();
    if (!plan.directory) {
        plan.entries.append({plan.name, item.size(), false});
        return {};
    }
    plan.source = item.canonicalFilePath();
    if (plan.source.isEmpty())
        return QStringLiteral("The source folder is no longer available.");
    const QFileInfo root(plan.source);
    const QFileInfo output(destination.filePath(plan.destinationName));
    if (isWithinFolder(root, QFileInfo(destination.absolutePath()), canceled)
        || (output.isDir() && (isWithinFolder(root, output, canceled) || isWithinFolder(output, root, canceled))))
        return QStringLiteral("Source and destination folders cannot overlap.");
    return collectFolder(QDir(plan.source), root, plan.entries, canceled);
}

QString copyToTarget(const QString &source, const FileTarget &target, bool move, const CancellationCheck &canceled,
                     const std::function<void(qint64)> &progress)
{
    if (canceled())
        return {};
    if (move) {
        const RenameAttempt direct = placeByRename(source, target);
        if (direct.status == RenameStatus::Renamed)
            return {};
        if (direct.status == RenameStatus::Failed)
            return direct.error;
    }

    // Only expose complete files. Once published, finish the move before honoring Cancel.
    QTemporaryDir stage(QFileInfo(target.path).absoluteDir().filePath(QStringLiteral(".vovacommander-copy-XXXXXX")));
    if (!stage.isValid())
        return QStringLiteral("Cannot create a temporary folder in the destination.");
    const QString stagedFile = stage.filePath(QStringLiteral("contents"));
    const QString error = transferFile(source, stagedFile, canceled, progress);
    if (!error.isEmpty() || canceled())
        return error;
    const RenameAttempt published = placeByRename(stagedFile, target);
    if (published.status != RenameStatus::Renamed)
        return QStringLiteral("Cannot place the copied file in the destination. %1").arg(published.error);
    if (move && !QFile::remove(source))
        return QStringLiteral("The file was copied, but its source could not be removed.");
    return {};
}

QString transferEntry(const Entry &entry, const QString &source, const QString &destination, bool move,
                      TransferContext &context)
{
    const QFileInfo item(source);
    if (!item.isFile() || item.isSymLink() || item.isJunction() || item.size() != entry.size)
        return QStringLiteral("The file changed after the transfer was planned.");

    const FileTarget target = context.conflicts.resolve(source, destination, context.batch, context.canceled);
    if (!target.error.isEmpty() || target.action == FileConflictAction::Abort)
        return target.error;
    if (target.action == FileConflictAction::Skip) {
        context.progress.update([&](Progress &state) {
            --state.totalFiles;
            state.totalBytes -= entry.size;
        });
        return {};
    }

    qint64 lastReported = 0;
    context.progress.update([&](Progress &state) {
        state.fileName = QDir::toNativeSeparators(entry.relativePath);
        state.fileSize = entry.size;
        state.fileBytes = 0;
        state.fileFinished = false;
    });
    const QString error = copyToTarget(source, target, move, context.canceled, [&](qint64 bytes) {
        context.progress.update([&](Progress &state) {
            state.fileBytes = qBound<qint64>(0, bytes, entry.size);
            state.transferredBytes += qMax<qint64>(0, bytes - lastReported);
            lastReported = qMax(lastReported, bytes);
        });
    });
    context.progress.update([&](Progress &state) {
        if (error.isEmpty() && !context.canceled()) {
            ++state.completedFiles;
            state.completedBytes += entry.size;
            state.fileBytes = entry.size;
            state.fileFinished = true;
        } else {
            state.fileBytes = 0;
        }
    });
    return error;
}

QString transferItem(const TransferItem &item, const QDir &destination, bool move,
                     TransferContext &context)
{
    const QString target = destination.filePath(item.destinationName);
    if (!item.directory)
        return transferEntry(item.entries.constFirst(), item.source, target, move, context);

    const QFileInfo root(item.source);
    if (!isRegularDirectory(root))
        return QStringLiteral("The source folder changed after the transfer was planned.");

    const bool merge = isRegularDirectory(QFileInfo(target));
    if (merge && (isWithinFolder(root, QFileInfo(target), context.canceled)
                  || isWithinFolder(QFileInfo(target), root, context.canceled)))
        return QStringLiteral("Source and destination folders cannot overlap.");
    if (!merge && hasFileSystemEntry(target))
        return QStringLiteral("The destination name is already in use by a file or link.");
    std::unique_ptr<QTemporaryDir> staging;
    QDir output(target);
    if (!merge && move) {
        if (context.canceled())
            return {};
        if (!destination.mkdir(item.destinationName))
            return QStringLiteral("Cannot create the destination folder.");
    } else if (!merge) {
        // Keep incomplete new folders out of the destination's final path.
        staging = std::make_unique<QTemporaryDir>(destination.filePath(QStringLiteral(".vovacommander-copy-XXXXXX")));
        if (!staging->isValid() || !QDir(staging->path()).mkdir(QStringLiteral("contents")))
            return QStringLiteral("Cannot create a temporary folder in the destination.");
        output = QDir(staging->filePath(QStringLiteral("contents")));
    }

    const QDir source(item.source);
    const Progress before = context.progress.snapshot();
    const QDir outputRoot(output.canonicalPath());
    QString error;
    for (const Entry &entry : item.entries) {
        if (context.canceled())
            break;
        const QString outputPath = output.filePath(entry.relativePath);
        const QString parentPath = QFileInfo(outputPath).absoluteDir().canonicalPath();
        const QString relativeParent = outputRoot.relativeFilePath(parentPath);
        if (parentPath.isEmpty() || relativeParent == QStringLiteral("..")
            || relativeParent.startsWith(QStringLiteral("../")) || QDir::isAbsolutePath(relativeParent)) {
            error = QStringLiteral("The destination folder changed during the copy.");
            break;
        }
        if (entry.directory) {
            const QFileInfo folder(source.filePath(entry.relativePath));
            if (!isRegularDirectory(folder))
                error = QStringLiteral("Folder “%1” changed after the transfer was planned.").arg(entry.relativePath);
            else if (!isRegularDirectory(QFileInfo(outputPath)) && !output.mkdir(entry.relativePath))
                error = QStringLiteral("Cannot create a copy of folder “%1”.").arg(entry.relativePath);
        } else {
            error = transferEntry(entry, source.filePath(entry.relativePath), outputPath, move, context);
            if (!error.isEmpty())
                error = QStringLiteral("%1 — %2").arg(entry.relativePath, error);
        }
        if (!error.isEmpty())
            break;
    }
    // Only prune empty source directories. Skipped files keep their parents.
    if (move && !context.canceled()) {
        const auto prune = [&](const QString &path) {
            std::error_code ec;
            if (std::filesystem::is_empty(QFileInfo(path).filesystemAbsoluteFilePath(), ec)
                && !QDir().rmdir(path) && error.isEmpty())
                error = QStringLiteral("Cannot remove empty source folder %1.").arg(path);
            if (ec && error.isEmpty())
                error = QStringLiteral("Cannot inspect source folder %1.").arg(path);
        };
        if (error.isEmpty()) {
            for (auto it = item.entries.crbegin(); it != item.entries.crend() && !context.canceled(); ++it)
                if (it->directory)
                    prune(source.filePath(it->relativePath));
            if (!context.canceled())
                prune(item.source);
        }
    }
    if (staging) {
        if (error.isEmpty() && !context.canceled()
            && tryDirectRename(output.absolutePath(), target).status != RenameStatus::Renamed) {
            error = QStringLiteral("Cannot place the copied folder in the destination.");
        }
        if (!error.isEmpty() || context.canceled()) {
            context.progress.update([&](Progress &state) {
                state.completedBytes = before.completedBytes;
                state.completedFiles = before.completedFiles;
            });
        }
    }
    return error;
}

} // namespace

FileTransferResult runTransfer(const QList<QFileInfo> &items, const QString &source, const QString &destination,
                               const QString &targetName, bool move,
                               TransferProgress &progress, FileConflicts &conflicts, const CancellationCheck &canceled)
{
    FileTransferResult result;
    const bool mixedSources = std::any_of(items.cbegin(), items.cend(), [&](const QFileInfo &item) {
        return item.absolutePath() != source;
    });
    const QString targetPath = resolveDestination(source, destination, !move && (mixedSources || !targetName.isEmpty()));
    result.validDestination = !targetPath.isEmpty();
    if (!result.validDestination)
        return result;
    const QDir target(targetPath);
    QList<TransferItem> plans;
    qint64 totalFiles = 0;
    qint64 totalBytes = 0;
    for (const QFileInfo &item : items) {
        if (canceled())
            return result;
        TransferItem plan;
        const QString error = collectItem(item, target, targetName, plan, canceled);
        if (!error.isEmpty()) {
            result.failures.append(QStringLiteral("%1 — %2").arg(plan.name, error));
            continue;
        }
        for (const Entry &entry : std::as_const(plan.entries)) {
            if (!entry.directory) {
                ++totalFiles;
                totalBytes += entry.size;
            }
        }
        plans.append(std::move(plan));
    }
    progress.update([&](Progress &state) {
        state.totalFiles = totalFiles;
        state.totalBytes = totalBytes;
        state.preparing = false;
    });
    const CancellationCheck stop = [&] { return canceled() || conflicts.aborted(); };
    TransferContext context{progress, conflicts, stop, totalFiles > 1};
    for (const TransferItem &plan : std::as_const(plans)) {
        if (stop())
            break;
        const QString error = transferItem(plan, target, move, context);
        if (!error.isEmpty())
            result.failures.append(QStringLiteral("%1 — %2").arg(plan.name, error));
    }
    return result;
}

} // namespace FileOperations
