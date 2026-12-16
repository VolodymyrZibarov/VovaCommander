#include "DirectoryScan.h"

#include <QDir>
#include <QFileInfo>
#include <QSet>
#include <QStringList>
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

DirectoryStats scanDirectory(const QString &path, const std::function<bool()> &canceled, bool followExternal)
{
    DirectoryStats stats;
    const QFileInfo selected(path);
    const bool linkedRoot = selected.isJunction() || selected.isSymLink();
    if (linkedRoot && !followExternal) {
        stats.externalLinks = true;
        return stats;
    }
    const QString root = resolvedPath(selected);
    if (root.isEmpty()) {
        stats.incomplete = true;
        return stats;
    }
    QStringList pending{root};
    QSet<QString> visited;
    while (!pending.isEmpty() && !canceled()) {
        const QFileInfo item(pending.takeLast());
        const bool link = item.isJunction() || item.isSymLink();
        if (!link && !followExternal && item.isFile()) {
            ++stats.files;
            stats.bytes += item.size();
            continue;
        }
        const QString target = resolvedPath(item);
        if (target.isEmpty()) {
            stats.incomplete = true;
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
            ++stats.files;
            stats.bytes += resolved.size();
            continue;
        }
        if (target != root)
            ++stats.folders;
        std::error_code error;
        std::filesystem::directory_iterator child(resolved.filesystemAbsoluteFilePath(), error), end;
        for (; !error && child != end && !canceled(); child.increment(error))
            pending.append(QFileInfo(child->path()).absoluteFilePath());
        stats.incomplete |= bool(error);
    }
    return stats;
}
