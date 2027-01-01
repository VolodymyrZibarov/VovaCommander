#include "FileOperations_p.h"

#include "FileConflicts.h"
#include "FileNames.h"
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

// A share supplies types and sizes with each listing and contains no links.
void collectShareFolder(const QString &path, const QString &relative, TransferItem &plan, TransferContext &context)
{
    ShareFolder listing;
    if (!context.conflicts.runWithRetry(path, context.canceled, [&] {
            listing = readShareFolder(path, context.canceled);
            return listing.error.isEmpty() ? QString() : QStringLiteral("Cannot read folder: %1").arg(listing.error);
        }))
        return;
    if (relative.isEmpty()) {
        plan.source = path;
        plan.directory = true;
    } else {
        plan.entries.append({relative, path, 0, true});
    }
    for (const auto &entry : std::as_const(listing.entries)) {
        if (context.canceled())
            return;
        if (context.skipUnwantedSystemFiles && isUnwantedSystemEntry(entry.name))
            continue;
        const QString child = path + u'/' + entry.name;
        const QString childPath = relative.isEmpty() ? entry.name : relative + u'/' + entry.name;
        if (entry.details.folder)
            collectShareFolder(child, childPath, plan, context);
        else if (entry.details.file)
            plan.entries.append({childPath, child, entry.details.size});
        else
            context.conflicts.fail(child, QStringLiteral("Unsupported file type."), context.canceled);
    }
}

// List the folders that hold many selected items instead of examining each item.
DetailsByPath selectedShareItems(const QList<QFileInfo> &items, const CancellationCheck &canceled)
{
    QHash<QString, int> folders;
    for (const auto &item : items) {
        if (listsInOneRequest(item.absoluteFilePath()))
            ++folders[item.absolutePath()];
    }
    DetailsByPath result;
    for (auto folder = folders.cbegin(); folder != folders.cend() && !canceled(); ++folder) {
        if (folder.value() < 3)
            continue;
        const auto listing = readShareFolder(folder.key(), canceled);
        for (const auto &entry : listing.entries)
            result.insert(folder.key() + u'/' + entry.name, entry.details);
    }
    return result;
}

QString collectEntry(QFileInfo item, const QString &relative, TransferItem &plan, const QFileInfo &output,
                     bool move, QSet<QString> &ancestors, TransferContext &context)
{
    const bool root = relative.isEmpty();
    const QString name = root ? plan.name : relative;
    const bool linked = item.isSymLink() || item.isJunction();
    if (linked) {
#ifdef Q_OS_LINUX
        if (move || !context.conflicts.followLinks(item.filePath(), context.canceled)) {
            plan.entries.append({name, item.absoluteFilePath(), 0, false, true});
            return {};
        }
        const QString resolved = item.canonicalFilePath();
        if (resolved.isEmpty())
            return QStringLiteral("The symbolic link is broken, inaccessible or cyclic.");
        item = QFileInfo(resolved);
#else
        return QStringLiteral("Cannot transfer a linked item.");
#endif
    }
    if (item.isFile()) {
        plan.entries.append({name, item.absoluteFilePath(), item.size()});
        return {};
    }
    if (!item.isDir())
        return item.exists() ? QStringLiteral("Unsupported file type.") : QStringLiteral("The item is no longer available.");

    const QString path = item.canonicalFilePath();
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

    if (listsInOneRequest(path)) {
        collectShareFolder(path, relative, plan, context);
        return {};
    }

    std::error_code error;
    std::filesystem::directory_iterator entry;
    if (!context.conflicts.runWithRetry(path, context.canceled, [&] {
            entry = std::filesystem::directory_iterator(folder.filesystemAbsoluteFilePath(), error);
            return error ? QStringLiteral("Cannot read folder: %1").arg(QString::fromLocal8Bit(error.message())) : QString();
        }))
        return {};
    if (root) {
        plan.source = path;
        plan.directory = true;
    } else {
        plan.entries.append({relative, path, 0, true});
    }
    ancestors.insert(path);
    const std::filesystem::directory_iterator end;
    for (; !error && entry != end && !context.canceled(); entry.increment(error)) {
        const QFileInfo child(entry->path());
        if (context.skipUnwantedSystemFiles && isUnwantedSystemEntry(child.fileName()))
            continue;
        const QString childPath = root ? child.fileName() : relative + u'/' + child.fileName();
        const QString reason = collectEntry(child, childPath, plan, output, move, ancestors, context);
        if (!reason.isEmpty())
            context.conflicts.fail(child.absoluteFilePath(), reason, context.canceled);
    }
    ancestors.remove(path);
    if (error)
        context.conflicts.fail(path, QStringLiteral("Cannot finish reading folder: %1").arg(QString::fromLocal8Bit(error.message())), context.canceled);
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
    const auto modified = entry.member ? QDateTime() : QFileInfo(source).lastModified();
    const auto sourceChanged = [&] {
        const QFileInfo current(source);
        return current.isSymLink() != entry.link || current.isJunction()
            || (!entry.link && (!current.isFile() || current.size() != entry.size || current.lastModified() != modified));
    };
    if (move) {
        RenameAttempt direct{};
        bool retry = false;
        const bool ok = context.conflicts.runWithRetry(source, canceled, [&]() -> QString {
            if (retry && sourceChanged())
                return QStringLiteral("The source changed during the move.");
            retry = true;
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

    const auto removeFile = [&](const QString &path, bool destination) -> QString {
        QFile file(path);
#ifdef Q_OS_WIN
        if (isReadOnlyFile(path)) {
            if (!allowReadOnly(destination))
                return {};
            bool removed = false;
            const auto error = withReadOnlyCleared(path, [&] {
                removed = file.remove();
                return removed;
            });
            return !error.isEmpty() || removed ? error : file.errorString();
        }
#else
        Q_UNUSED(destination);
#endif
        return file.remove() ? QString() : file.errorString();
    };

    const QString inputPath = entry.member ? context.archivePath : source;
    if (target.action == FileConflictAction::Overwrite || target.action == FileConflictAction::RenameExisting) {
        const bool ready = context.conflicts.runWithRetry(inputPath, canceled, [&]() -> QString {
#ifndef Q_OS_LINUX
            const QFileInfo existing(target.path);
            if (!existing.isFile() || existing.isSymLink() || existing.isJunction())
                return QStringLiteral("The destination is no longer a regular file.");
#endif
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
            return removeFile(target.path, true);
        }, target.path);
        if (!ready || !skipReason.isEmpty())
            return false;
    }
    // Never repeat a successful overwrite, backup rename or copy on Retry.
    bool retryCopy = false;
    const bool copied = context.conflicts.runWithRetry(inputPath, canceled, [&]() -> QString {
        if (retryCopy && !entry.member && sourceChanged())
            return QStringLiteral("The source changed during the copy.");
        retryCopy = true;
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
    const auto copiedTime = QFileInfo(target.path).lastModified();
    return context.conflicts.runWithRetry(source, canceled, [&]() -> QString {
        const QFileInfo output(target.path);
        if (entry.link != output.isSymLink() || output.isJunction()
            || (!entry.link && (!output.isFile() || output.size() != entry.size || output.lastModified() != copiedTime)))
            return QStringLiteral("The destination changed. The source was not removed.");
        if (sourceChanged())
            return QStringLiteral("Copied, but the source changed and was not removed.");
        const QString reason = removeFile(source, false);
        return reason.isEmpty() ? QString() : QStringLiteral("Copied, but could not remove the source. %1").arg(reason);
    });
}

QString transferEntry(const Entry &entry, const QString &destination, bool move,
                      TransferContext &context)
{
    const QString &source = entry.source;
    const QFileInfo item(source);
    if (!entry.member && (entry.link != item.isSymLink() || item.isJunction()
        || (!entry.link && (!item.isFile() || item.size() != entry.size))))
        return QStringLiteral("The file changed after the transfer was planned.");

    if (entry.member && QFileInfo(destination) == QFileInfo(context.archivePath))
        return QStringLiteral("Cannot overwrite the source ZIP archive.");
    const FileTarget target = context.conflicts.resolve(source, destination, context.batch, context.canceled);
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

    const QFileInfo root(item.source);
    if (!context.reader && !isRegularDirectory(root))
        return QStringLiteral("The source folder changed after the transfer was planned.");

    const bool merge = isRegularDirectory(QFileInfo(target));
    if (!context.reader && merge && (isWithinFolder(root, QFileInfo(target), context.canceled)
                  || isWithinFolder(QFileInfo(target), root, context.canceled)))
        return QStringLiteral("Source and destination folders cannot overlap.");
    if (!merge && hasFileSystemEntry(target))
        return QStringLiteral("The destination name is already in use by a file or link.");
    const QDir output(target);
    if (context.canceled())
        return {};
    if (!merge && !context.conflicts.runWithRetry(item.source, context.canceled, [&] {
            return destination.mkdir(item.destinationName) ? QString() : QStringLiteral("Cannot create the destination folder.");
        }, target))
        return {};
    const QDir outputRoot(output.canonicalPath());
    QString skippedFolder;
    QSet<QString> createdFolders;
    for (const Entry &entry : item.entries) {
        if (context.canceled())
            break;
        if (!skippedFolder.isEmpty() && entry.relativePath.startsWith(skippedFolder))
            continue;
        skippedFolder.clear();
        const QString outputPath = output.filePath(entry.relativePath);
        const QString parentPath = QFileInfo(outputPath).absoluteDir().canonicalPath();
        const QString relativeParent = outputRoot.relativeFilePath(parentPath);
        QString reason;
        if (parentPath.isEmpty() || relativeParent == QStringLiteral("..")
            || relativeParent.startsWith(QStringLiteral("../")) || QDir::isAbsolutePath(relativeParent)) {
            reason = QStringLiteral("The destination folder changed during the transfer.");
        } else if (entry.directory) {
            if (!context.reader && !isRegularDirectory(QFileInfo(entry.source)))
                reason = QStringLiteral("The source folder changed after the transfer was planned.");
            else if (!context.conflicts.runWithRetry(entry.source, context.canceled, [&] {
                         return isRegularDirectory(QFileInfo(outputPath)) || output.mkdir(entry.relativePath)
                             ? QString() : QStringLiteral("Cannot create the destination folder.");
                     }, outputPath))
                skippedFolder = entry.relativePath + u'/';
            else if (move)
                createdFolders.insert(entry.source);
        } else {
            reason = transferEntry(entry, outputPath, move, context);
        }
        if (!reason.isEmpty()) {
            context.conflicts.fail(QDir(item.source).filePath(entry.relativePath), reason, context.canceled);
            if (entry.directory)
                skippedFolder = entry.relativePath + u'/';
        }
    }
    // Only prune folders with a destination. Skipped children keep their parents.
    if (move && !context.canceled()) {
        const auto prune = [&](const QString &path) {
            context.conflicts.runWithRetry(path, context.canceled, [&] {
                std::error_code ec;
                if (std::filesystem::is_empty(QFileInfo(path).filesystemAbsoluteFilePath(), ec)
                    && !QDir().rmdir(path))
                    return QStringLiteral("Cannot remove empty source folder.");
                return ec ? QString::fromLocal8Bit(ec.message()) : QString();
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
    const auto known = archive ? DetailsByPath() : selectedShareItems(items, stop);
    for (QFileInfo item : items) {
        if (stop())
            break;
        item.refresh();
        const auto details = known.constFind(item.absoluteFilePath());
        const bool knownFile = details != known.cend() && details->file;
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
        if (move && !knownFile && isRegularDirectory(item) && !hasFileSystemEntry(output.filePath())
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
        if (knownFile)
            plan.entries.append({plan.name, plan.source, details->size});
        const QString error = knownFile ? QString() : archive
            ? collectZipEntries(selected[plan.name], *archive, plan, stop)
            : collectEntry(item, {}, plan, output, move, ancestors, context);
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
