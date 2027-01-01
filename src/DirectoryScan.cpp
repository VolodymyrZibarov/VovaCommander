#include "DirectoryScan.h"
#include "FolderReader.h"
#include "UserSettings.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QSet>
#include <QList>

namespace {

QString resolvedPath(const QFileInfo &item)
{
    if (item.isJunction())
        return QFileInfo(item.junctionTarget()).canonicalFilePath();
    if (item.isSymLink())
        return QFileInfo(item.symLinkTarget()).canonicalFilePath();
    return item.canonicalFilePath();
}

}

DirectoryStats scanDirectory(const QString &path, const std::function<bool()> &canceled, ScanLinks links,
                             const std::function<void(const DirectoryStats &)> &progress,
                             const std::function<void(const QString &)> &unreadable)
{
    DirectoryStats stats;
    const auto recordFailure = [&](const QFileInfo &folder) {
        stats.incomplete = true;
        if (unreadable)
            unreadable(folder.absoluteFilePath());
    };
    const bool followExternal = links == ScanLinks::FollowExternal;
    const QFileInfo selected(path);
    const bool linkedRoot = selected.isJunction() || selected.isSymLink();
    if (linkedRoot && !followExternal) {
        stats.externalLinks = links == ScanLinks::DetectExternal;
        return stats;
    }
    const QString root = resolvedPath(selected);
    if (root.isEmpty()) {
        recordFailure(selected);
        return stats;
    }
    QElapsedTimer lastUpdate;
    const auto report = [&] {
        if (progress && (!lastUpdate.isValid() || lastUpdate.elapsed() >= 100)) {
            progress(stats);
            lastUpdate.start();
        }
    };
    const auto countFile = [&](qint64 size) {
        ++stats.files;
        stats.bytes += size;
        report();
    };

    FolderReader reader(canceled, skipUnwantedSystemFilesEnabled());
    QList<FolderItem> pending{QFileInfo(root)};
    QSet<QString> visited;
    while (!pending.isEmpty() && !canceled()) {
        const FolderItem item = pending.takeLast();
        const bool link = item.isLink();
        if (link && links == ScanLinks::Skip)
            continue;
        // Listed details identify a plain item at its own path.
        const QString target = item.details() ? item.info().absoluteFilePath() : resolvedPath(item.info());
        if (target.isEmpty()) {
            if (!link || followExternal)
                recordFailure(item.info());
            continue;
        }
        if (link) {
            const QString relative = QDir(root).relativeFilePath(target);
            if (relative != QStringLiteral("..") && !relative.startsWith(QStringLiteral("../"))
                && !QDir::isAbsolutePath(relative))
                continue;
            stats.externalLinks = true;
            if (!followExternal)
                continue;
        }
#ifdef Q_OS_WIN
        const QString key = target.toCaseFolded();
#else
        const QString &key = target;
#endif
        if (visited.contains(key))
            continue;
        visited.insert(key);
        const FolderItem resolved = item.details() ? item : FolderItem(QFileInfo(target));
        if (resolved.isFile()) {
            countFile(resolved.size());
            continue;
        }
        if (target != root) {
            ++stats.folders;
            report();
        }
        reader.open(target);
        while (reader.next()) {
            // Count ordinary files during enumeration, even in a single huge folder.
            const auto &entry = reader.item();
            if (!followExternal && !entry.isLink() && entry.isFile())
                countFile(entry.size());
            else
                pending.append(entry);
        }
        if (!reader.error().isEmpty())
            recordFailure(resolved.info());
    }
    return stats;
}
