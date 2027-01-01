#include "DirectoryScan.h"
#include "FileNames.h"
#include "NetworkTask.h"
#include "UserSettings.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QSet>
#include <QList>
#include <filesystem>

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
    const bool skipUnwanted = skipUnwantedSystemFilesEnabled();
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

    if (listsInOneRequest(root) && QFileInfo(root).isDir()) {
        // SMB servers resolve links themselves, so a share contains only files and folders.
        QStringList folders{root};
        while (!folders.isEmpty() && !canceled()) {
            const QString folder = folders.takeLast();
            const auto listing = readShareFolder(folder, canceled);
            for (const auto &entry : listing.entries) {
                if (skipUnwanted && isUnwantedSystemEntry(entry.name))
                    continue;
                if (entry.details.folder) {
                    ++stats.folders;
                    report();
                    folders.append(folder + u'/' + entry.name);
                } else {
                    countFile(entry.details.size);
                }
            }
            if (!listing.error.isEmpty())
                recordFailure(QFileInfo(folder));
        }
        return stats;
    }

    QList<QFileInfo> pending{QFileInfo(root)};
    QSet<QString> visited;
    while (!pending.isEmpty() && !canceled()) {
        const QFileInfo item = pending.takeLast();
        const bool link = item.isJunction() || item.isSymLink();
        if (link && links == ScanLinks::Skip)
            continue;
        const QString target = resolvedPath(item);
        if (target.isEmpty()) {
            if (!link || followExternal)
                recordFailure(item);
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
        const QFileInfo resolved(target);
        if (resolved.isFile()) {
            countFile(resolved.size());
            continue;
        }
        if (target != root) {
            ++stats.folders;
            report();
        }
        std::error_code error;
        std::filesystem::directory_iterator child(resolved.filesystemAbsoluteFilePath(), error), end;
        for (; !error && child != end && !canceled(); child.increment(error)) {
            // Count ordinary files during enumeration, even in a single huge folder.
            const QFileInfo entry(child->path());
            if (skipUnwanted && isUnwantedSystemEntry(entry.fileName()))
                continue;
            if (!followExternal && !entry.isJunction() && !entry.isSymLink() && entry.isFile())
                countFile(entry.size());
            else
                pending.append(entry);
        }
        if (error)
            recordFailure(resolved);
    }
    return stats;
}
