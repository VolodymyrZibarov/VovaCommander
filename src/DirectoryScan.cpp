#include "DirectoryScan.h"

#include <QDirListing>
#include <QFileInfo>
#include <QStringList>

DirectoryStats scanDirectory(const QString &path, const std::function<bool()> &canceled)
{
    DirectoryStats stats;
    QStringList pending{path};
    while (!pending.isEmpty() && !canceled()) {
        const QFileInfo folder(pending.takeLast());
        if (!folder.isDir() || !folder.isReadable()) {
            stats.incomplete = true;
            continue;
        }
        for (const auto &entry : QDirListing(folder.absoluteFilePath(), QDirListing::IteratorFlag::IncludeHidden)) {
            if (canceled())
                return stats;
            const QFileInfo item = entry.fileInfo();
            if (item.isJunction() || item.isSymLink())
                continue;
            if (item.isDir()) {
                ++stats.folders;
                pending.append(item.absoluteFilePath());
            } else if (item.isFile()) {
                ++stats.files;
                stats.bytes += item.size();
            }
        }
    }
    return stats;
}
