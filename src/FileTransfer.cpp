#include "FileOperations_p.h"

#include "FileConflicts.h"
#include "FileNames.h"
#include "FolderReader.h"
#include "UserSettings.h"
#include "ZipBrowser.h"

#include <QDateTime>
#include <QDir>
#include <QMap>
#include <QFile>
#include <QSet>

#include <algorithm>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>

namespace FileOperations {
namespace {

struct Entry
{
    QString relativePath;
    QString source;
    qint64 size = 0;
    bool directory = false;
    bool link = false;
    const ZipMember *member = nullptr;
};

struct TransferItem
{
    QString name;
    QString source;
    QString destinationName;
    QString originalPath;
    bool incomplete = false;
    QList<Entry> entries;
    bool directory = false;
};

struct TransferContext
{
    TransferProgress &progress;
    FileConflicts &conflicts;
    const CancellationCheck &canceled;
    bool batch = false;
    bool skipped = false;
    bool skipUnwantedSystemFiles = true;
    QStringList skippedFiles;
    ZipReader *reader = nullptr;
    QString archivePath;
};

bool isRegularDirectory(const QFileInfo &item)
{
    return item.isDir() && !item.isSymLink() && !item.isJunction();
}

RenameAttempt placeByRename(const QString &source, const FileTarget &target)
{
    QString backup;
    if (target.action == FileConflictAction::RenameExisting && hasFileSystemEntry(target.path)) {
        if (!target.link && QFileInfo(target.path).isDir())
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

QString collectEntry(FolderItem item, const QString &relative, TransferItem &plan, const QFileInfo &output,
                     bool move, QSet<QString> &ancestors, TransferContext &context)
{
    const bool root = relative.isEmpty();
    const QString name = root ? plan.name : relative;
    const bool linked = item.isLink();
    if (linked) {
#ifdef Q_OS_LINUX
        if (move || !context.conflicts.followLinks(item.info().filePath(), context.canceled)) {
            plan.entries.append({name, item.info().absoluteFilePath(), 0, false, true});
            return {};
        }
        const QString resolved = item.info().canonicalFilePath();
        if (resolved.isEmpty())
            return QStringLiteral("The symbolic link is broken, inaccessible or cyclic.");
        item = QFileInfo(resolved);
#else
        return QStringLiteral("Cannot transfer a linked item.");
#endif
    }
    if (item.isFile()) {
        plan.entries.append({name, item.info().absoluteFilePath(), item.size()});
        return {};
    }
    if (!item.isFolder())
        return item.exists() ? QStringLiteral("Unsupported file type.") : QStringLiteral("The item is no longer available.");

    // Folders listed with their details are not links, so only the root needs resolving.
    const QString path = !root && item.details() ? item.info().absoluteFilePath() : item.info().canonicalFilePath();
    if (path.isEmpty())
        return QStringLiteral("The source folder is no longer available.");
    if (ancestors.contains(path))
        return QStringLiteral("Following this link would create a folder cycle.");
    const QFileInfo folder(path);
    // Only roots and followed links can introduce a new tree.
    if (root || linked) {
        if (isWithinFolder(folder, QFileInfo(output.absolutePath()), context.canceled)
            || (output.isDir() && (isWithinFolder(folder, output, context.canceled)
                                   || isWithinFolder(output, folder, context.canceled))))
            return QStringLiteral("Source and destination folders cannot overlap.");
    }

    FolderReader reader(context.canceled, context.skipUnwantedSystemFiles);
    if (!context.conflicts.runWithRetry(path, context.canceled, [&] {
            const QString error = reader.open(path);
            return error.isEmpty() ? error : QStringLiteral("Cannot read folder: %1").arg(error);
        }))
        return {};
    if (root) {
        plan.source = path;
        plan.directory = true;
    } else {
        plan.entries.append({relative, path, 0, true});
    }
    ancestors.insert(path);
    while (reader.next()) {
        const QFileInfo &child = reader.item().info();
        const QString childPath = root ? child.fileName() : relative + u'/' + child.fileName();
        const QString reason = collectEntry(reader.item(), childPath, plan, output, move, ancestors, context);
        if (!reason.isEmpty())
            context.conflicts.fail(child.absoluteFilePath(), reason, context.canceled);
    }
    ancestors.remove(path);
    if (!reader.error().isEmpty())
        context.conflicts.fail(path, QStringLiteral("Cannot finish reading folder: %1").arg(reader.error()), context.canceled);
    return {};
}

// Include implicit folders. Sorting with a trailing slash keeps each subtree
// together so the normal transfer loop can skip an inaccessible folder.
QString collectZipEntries(const QList<const ZipMember *> &members, const ZipSource &archive,
                          TransferItem &plan, const CancellationCheck &canceled)
{
    if (members.isEmpty())
        return QStringLiteral("The selected ZIP entry is no longer available.");
    QMap<QString, const ZipMember *> paths;
    const QString root = archive.prefix + plan.name;
    plan.source = archive.path + '/' + root;
    for (const auto *member : members) {
        if (canceled())
            return {};
        const QString relative = member->path.mid(root.size() + 1);
        const auto duplicate = [&] {
            return QStringLiteral("Duplicate or conflicting ZIP path: %1").arg(member->path);
        };
        if (!member->directory) {
            if (paths.contains(relative) || paths.contains(relative + '/'))
                return duplicate();
            paths.insert(relative, member);
        }
        QString folder = member->directory ? relative : relative.section('/', 0, -2);
        if (relative.isEmpty() && !member->directory)
            continue;
        for (;;) {
            if (paths.contains(folder))
                return duplicate();
            const QString key = folder + '/';
            if (paths.contains(key))
                break;
            paths.insert(key, nullptr);
            if (folder.isEmpty())
                break;
            folder = folder.section('/', 0, -2);
        }
    }
    plan.directory = paths.contains("/");
    paths.remove("/");
    for (auto it = paths.cbegin(); it != paths.cend(); ++it) {
        if (canceled())
            return {};
        const auto *member = it.value();
        const QString relative = member ? it.key() : it.key().chopped(1);
        const QString source = relative.isEmpty() ? plan.source : plan.source + '/' + relative;
        plan.entries.append({relative.isEmpty() ? plan.name : relative, source, member ? member->size : 0,
                             !member, false, member});
    }
    return {};
}

bool copyToTarget(const Entry &entry, const FileTarget &target, bool move, TransferContext &context,
                     QString &skipReason, const std::function<void(qint64)> &progress)
{
    const auto &canceled = context.canceled;
    if (canceled())
        return false;
    const QString &source = entry.source;
#ifdef Q_OS_WIN
    bool approved = false;
    const auto allowReadOnly = [&](bool destination) {
        if (!approved) {
            const auto conflict = !move ? ReadOnlyConflict::CopyDestination
                : destination ? ReadOnlyConflict::MoveDestination : ReadOnlyConflict::MoveSource;
            approved = context.conflicts.confirmReadOnly(destination ? target.path : source, conflict, canceled);
        }
        if (!approved && !canceled())
            skipReason = destination ? QStringLiteral("Read-only destination") : QStringLiteral("Read-only source");
        return approved && !canceled();
    };
#else
    Q_UNUSED(skipReason);
#endif
    if (move) {
        RenameAttempt direct{};
        const bool ok = context.conflicts.runWithRetry(source, canceled, [&]() -> QString {
            direct = placeByRename(source, target);
#ifdef Q_OS_WIN
            if (direct.status != RenameStatus::Renamed && !canceled()) {
                const bool replace = target.action == FileConflictAction::Overwrite && isReadOnlyFile(target.path);
                if (replace || isReadOnlyFile(source)) {
                    // Get approval before a cross-volume move writes anything.
                    if (!allowReadOnly(replace))
                        return {};
                    if (direct.status == RenameStatus::Failed) {
                        const auto error = withReadOnlyCleared(replace ? target.path : source, [&] {
                            direct = placeByRename(source, target);
                            return direct.status == RenameStatus::Renamed;
                        }, replace ? QString() : target.path);
                        if (!error.isEmpty())
                            return error;
                    }
                }
            }
#endif
            return direct.error;
        }, target.path);
        if (!ok || !skipReason.isEmpty() || direct.status != RenameStatus::CopyRequired)
            return ok && direct.status == RenameStatus::Renamed;
    }

    const auto removeApproved = [&](const QString &path, bool destination) -> QString {
#ifdef Q_OS_WIN
        if (isReadOnlyFile(path)) {
            if (!allowReadOnly(destination))
                return {};
            QString reason;
            const auto error = withReadOnlyCleared(path, [&] {
                reason = removeFile(path);
                return reason.isEmpty();
            });
            return error.isEmpty() ? reason : error;
        }
#else
        Q_UNUSED(destination);
#endif
        return removeFile(path);
    };

    const QString inputPath = entry.member ? context.archivePath : source;
    if (target.action == FileConflictAction::Overwrite || target.action == FileConflictAction::RenameExisting) {
        const bool ready = context.conflicts.runWithRetry(inputPath, canceled, [&]() -> QString {
            // Overwriting removes the old file first. Keep it if the source cannot be read.
            if (entry.link) {
                std::error_code ec;
                if (std::filesystem::read_symlink(QFileInfo(source).filesystemFilePath(), ec).empty())
                    return QString::fromLocal8Bit(ec.message());
            } else if (QFile input(inputPath); !input.open(QIODevice::ReadOnly)) {
                return input.errorString();
            }
            if (!target.link && !entry.link) {
                std::error_code ec;
                if (std::filesystem::equivalent(QFileInfo(inputPath).filesystemAbsoluteFilePath(),
                                                QFileInfo(target.path).filesystemAbsoluteFilePath(), ec) || ec)
                    return QStringLiteral("Cannot safely replace the destination file.");
            }
            if (canceled())
                return {};
            if (target.action == FileConflictAction::RenameExisting) {
                const auto renamed = tryDirectRename(target.path, availableFileName(target.path));
                if (renamed.status != RenameStatus::Renamed)
                    return QStringLiteral("Cannot rename the existing file. %1").arg(renamed.error);
                return {};
            }
            return removeApproved(target.path, true);
        }, target.path);
        if (!ready || !skipReason.isEmpty())
            return false;
    }
    // Never repeat a successful overwrite, backup rename or copy on Retry.
    const bool copied = context.conflicts.runWithRetry(inputPath, canceled, [&]() -> QString {
        if (entry.member)
            return context.reader->extract(*entry.member, target.path, progress);
        if (entry.link) {
            std::error_code ec;
            std::filesystem::copy_symlink(QFileInfo(source).filesystemFilePath(), QFileInfo(target.path).filesystemFilePath(), ec);
            return ec ? QString::fromLocal8Bit(ec.message()) : QString();
        }
        return transferFile(source, target.path, canceled, progress);
    }, target.path);
    if (!copied || !move)
        return copied;
    // While a failed removal waits for an answer, the copy can disappear. Never remove the only remaining file.
    std::optional<QFileInfo> copy;
    return context.conflicts.runWithRetry(source, canceled, [&]() -> QString {
        if (copy) {
            const QFileInfo output(target.path);
            if (!hasFileSystemEntry(target.path) || output.isSymLink() != copy->isSymLink()
                || output.size() != copy->size() || output.lastModified() != copy->lastModified())
                return QStringLiteral("The destination changed. The source was not removed.");
        }
        const QString reason = removeApproved(source, false);
        if (reason.isEmpty())
            return {};
        if (!copy) {
            copy.emplace(target.path);
            copy->stat();
        }
        return QStringLiteral("Copied, but could not remove the source. %1").arg(reason);
    });
}

QString transferEntry(const Entry &entry, const QString &destination, bool move,
                      TransferContext &context, bool unused = false)
{
    const QString &source = entry.source;
    if (entry.member && QFileInfo(destination) == QFileInfo(context.archivePath))
        return QStringLiteral("Cannot overwrite the source ZIP archive.");
    // Creating the file reports a name that someone else has taken since.
    const FileTarget target = unused ? FileTarget{destination, FileConflictAction::KeepName, {}}
                                     : context.conflicts.resolve(source, destination, context.batch, context.canceled);
    if (!target.error.isEmpty() || target.action == FileConflictAction::Abort)
        return target.error;
    const auto skipEntry = [&](const QString &reason) {
        context.skipped = true;
        context.skippedFiles.append(QStringLiteral("%1: %2").arg(reason, QDir::toNativeSeparators(source)));
        context.progress.update([&](Progress &state) {
            --state.totalFiles;
            state.totalBytes -= entry.size;
        });
    };
    if (target.action == FileConflictAction::Skip) {
        skipEntry(QStringLiteral("Destination not overwritten"));
        return {};
    }

    qint64 lastReported = 0;
    context.progress.update([&](Progress &state) {
        state.fileName = QDir::toNativeSeparators(entry.relativePath);
        state.fileSize = entry.size;
        state.fileBytes = 0;
        state.fileFinished = false;
    });
    QString skipReason;
    const bool copied = copyToTarget(entry, target, move, context, skipReason, [&](qint64 bytes) {
        context.progress.update([&](Progress &state) {
            state.fileBytes = qBound<qint64>(0, bytes, entry.size);
            state.transferredBytes += qMax<qint64>(0, bytes - lastReported);
            lastReported = qMax(lastReported, bytes);
        });
    });
    if (!skipReason.isEmpty()) {
        skipEntry(skipReason);
        return {};
    }
    const bool completed = copied && !context.canceled();
    context.progress.update([&](Progress &state) {
        if (completed) {
            ++state.completedFiles;
            state.completedBytes += entry.size;
            state.fileBytes = entry.size;
            state.fileFinished = true;
        } else {
            state.fileBytes = 0;
        }
    });
    return {};
}

QString transferItem(const TransferItem &item, const QDir &destination, bool move,
                     TransferContext &context)
{
    const QString target = destination.filePath(item.destinationName);
    if (!item.directory)
        return transferEntry(item.entries.constFirst(), target, move, context);

    const bool merge = isRegularDirectory(QFileInfo(target));
    if (!merge && hasFileSystemEntry(target))
        return QStringLiteral("The destination name is already in use by a file or link.");
    const QDir output(target);
    if (context.canceled())
        return {};
    if (!merge && !context.conflicts.runWithRetry(item.source, context.canceled, [&] {
            return createFolder(target);
        }, target))
        return {};
    // Names in a new folder are free, so skip looking each one up on a share.
    const bool newShareFolder = !merge && listsInOneRequest(target);
    QSet<QString> usedNames;
    QString skippedFolder;
    QSet<QString> createdFolders;
    for (const Entry &entry : item.entries) {
        if (context.canceled())
            break;
        if (!skippedFolder.isEmpty() && entry.relativePath.startsWith(skippedFolder))
            continue;
        skippedFolder.clear();
        const QString outputPath = output.filePath(entry.relativePath);
        if (entry.directory) {
            if (!context.conflicts.runWithRetry(entry.source, context.canceled, [&] {
                    const QString error = createFolder(outputPath);
                    return error.isEmpty() || isRegularDirectory(QFileInfo(outputPath)) ? QString() : error;
                }, outputPath))
                skippedFolder = entry.relativePath + u'/';
            else if (move)
                createdFolders.insert(entry.source);
        } else {
            // Servers usually ignore case, so names that differ only in case still conflict.
            const QString name = entry.relativePath.toCaseFolded();
            const bool unused = newShareFolder && !usedNames.contains(name);
            usedNames.insert(name);
            const QString reason = transferEntry(entry, outputPath, move, context, unused);
            if (!reason.isEmpty())
                context.conflicts.fail(QDir(item.source).filePath(entry.relativePath), reason, context.canceled);
        }
    }
    // Only prune folders with a destination. Skipped children keep their parents.
    if (move && !context.canceled()) {
        const auto prune = [&](const QString &path) {
            context.conflicts.runWithRetry(path, context.canceled, [&] {
                const QString error = removeFolder(path);
                if (error.isEmpty())
                    return error;
                std::error_code ec;
                const bool empty = std::filesystem::is_empty(QFileInfo(path).filesystemAbsoluteFilePath(), ec);
                if (ec)
                    return QString::fromLocal8Bit(ec.message());
                return empty ? error : QString();
            });
        };
        for (auto it = item.entries.crbegin(); it != item.entries.crend() && !context.canceled(); ++it)
            if (it->directory && createdFolders.contains(it->source))
                prune(it->source);
        if (!context.canceled())
            prune(item.source);
    }
    return {};
}

} // namespace

FileTransferResult runTransfer(const QList<QFileInfo> &items, const QString &source, const QString &destination,
                               const QString &targetName, TransferMode mode,
                               TransferProgress &progress, FileConflicts &conflicts, const CancellationCheck &canceled,
                               const ZipSource *archive)
{
    const bool move = mode == TransferMode::Move;
    const bool paste = mode == TransferMode::Paste;
    FileTransferResult result;
    if (archive && move)
        return {false, {}};
    const bool mixedSources = std::any_of(items.cbegin(), items.cend(), [&](const QFileInfo &item) {
        return item.absolutePath() != source;
    });
    const bool allowSameFolder = move
        ? mixedSources || (items.size() == 1 && !targetName.isEmpty() && targetName != items.first().fileName())
        : paste || archive || mixedSources || !targetName.isEmpty();
    const QString targetPath = resolveDestination(source, destination, allowSameFolder);
    result.validDestination = !targetPath.isEmpty();
    if (!result.validDestination)
        return result;
    const QDir target(targetPath);
    QList<TransferItem> plans;
    qint64 totalFiles = 0;
    qint64 totalBytes = 0;
    const CancellationCheck stop = [&] { return canceled() || conflicts.aborted(); };
    TransferContext context{progress, conflicts, stop};
    context.skipUnwantedSystemFiles = skipUnwantedSystemFilesEnabled();
    std::unique_ptr<ZipReader> reader;
    QHash<QString, QList<const ZipMember *>> selected;
    if (archive) {
        reader = std::make_unique<ZipReader>(archive->path, stop);
        if (const auto error = reader->open(); !error.isEmpty())
            return {true, {error + ": " + QDir::toNativeSeparators(archive->path)}};
        context.reader = reader.get();
        context.archivePath = archive->path;
        for (const auto &item : items)
            selected.insert(item.fileName(), {});
        for (const auto &member : archive->members) {
            if (stop())
                return result;
            if (!member.path.startsWith(archive->prefix))
                continue;
            const QString relative = member.path.mid(archive->prefix.size());
            auto group = selected.find(relative.section('/', 0, 0));
            if (group != selected.end() && safeArchivePath(member.path))
                group.value().append(&member);
        }
    }
    const auto selection = archive ? QList<FolderItem>(items.cbegin(), items.cend()) : examineItems(items, stop);
    for (const FolderItem &selectedItem : selection) {
        if (stop())
            break;
        const QFileInfo &item = selectedItem.info();
        TransferItem plan;
        plan.name = item.fileName();
        plan.source = item.absoluteFilePath();
        plan.originalPath = plan.source;
        if (move && mixedSources && targetName.isEmpty() && item.absoluteDir().canonicalPath() == targetPath)
            continue;
        plan.destinationName = targetName.isEmpty() ? plan.name : targetName;
        // Decide per item in the worker, including mixed clipboard selections
        // and pastes queued behind a previous copy into this folder.
        if (paste && item.absoluteDir() == target)
            plan.destinationName = QFileInfo(availableFileName(target.filePath(plan.name))).fileName();
        const QFileInfo output(target.filePath(plan.destinationName));
        // Rename an intact tree before visiting any of its children.
        if (move && selectedItem.isFolder() && !selectedItem.isLink() && !hasFileSystemEntry(output.filePath())
            && !isWithinFolder(item, QFileInfo(output.absolutePath()), stop) && !stop()) {
            const auto renamed = tryDirectRename(plan.source, output.filePath());
            if (renamed.status == RenameStatus::Renamed) {
                progress.completeItem(plan.originalPath);
                continue;
            }
            // A cross-volume move or a filesystem without directory rename
            // support still uses the per-entry transfer below.
        }
        QSet<QString> ancestors;
        const auto failuresBefore = conflicts.failures().size();
        const QString error = archive
            ? collectZipEntries(selected[plan.name], *archive, plan, stop)
            : collectEntry(selectedItem, {}, plan, output, move, ancestors, context);
        if (!error.isEmpty()) {
            conflicts.fail(plan.source, error, stop);
            continue;
        }
        if (!plan.directory && plan.entries.isEmpty())
            continue;
        for (const Entry &entry : std::as_const(plan.entries)) {
            if (!entry.directory) {
                if (entry.size > std::numeric_limits<qint64>::max() - totalBytes)
                    return {true, {QStringLiteral("The total transfer size is too large.")}};
                ++totalFiles;
                totalBytes += entry.size;
            }
        }
        plan.incomplete = conflicts.failures().size() != failuresBefore;
        plans.append(std::move(plan));
    }
    progress.update([&](Progress &state) {
        state.totalFiles = totalFiles;
        state.totalBytes = totalBytes;
        state.preparing = false;
    });
    context.batch = totalFiles > 1;
    for (const TransferItem &plan : std::as_const(plans)) {
        if (stop())
            break;
        context.skipped = false;
        const auto failuresBefore = conflicts.failures().size();
        const QString error = transferItem(plan, target, move, context);
        if (!error.isEmpty())
            conflicts.fail(plan.source, error, stop);
        else if (!plan.incomplete && !context.skipped && !stop() && conflicts.failures().size() == failuresBefore)
            progress.completeItem(plan.originalPath);
    }
    result.skippedFiles = std::move(context.skippedFiles);
    result.failures = conflicts.failures();
    return result;
}

} // namespace FileOperations
