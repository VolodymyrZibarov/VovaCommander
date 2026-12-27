#include "SpaceTree.h"

#include <QDir>
#include <QFileInfo>
#include <QStorageInfo>
#include <algorithm>
#include <filesystem>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#endif

QString SpaceNode::path() const
{
    QStringList parts;
    auto *node = this;
    while (node->parent) {
        parts.prepend(node->name);
        node = node->parent;
    }
    return parts.isEmpty() ? node->name : QDir(node->name).filePath(parts.join(u'/'));
}

bool SpaceNode::gone() const
{
    return removed || (parent && parent->gone());
}

void SpaceNode::markRemoved()
{
    if (gone())
        return;
    removed = true;
    const auto delta = bytes - removedBytes;
    for (auto *node = this; node; node = node->parent)
        node->removedBytes += delta;
}

bool SpaceTree::wholeDrive() const
{
#ifdef Q_OS_WIN
    return capacity > 0 && root.name.compare(volume, Qt::CaseInsensitive) == 0;
#else
    return capacity > 0 && root.name == volume;
#endif
}

qint64 SpaceTree::unknown() const
{
    return qMax<qint64>(0, capacity - free - root.bytes);
}

namespace {

void collect(SpaceNode &folder, const QString &path, const std::atomic_bool &cancel, int &errors)
{
    std::error_code error;
    std::filesystem::directory_iterator it(QDir(path).filesystemPath(), error), end;
    for (; !error && it != end; it.increment(error)) {
        if (cancel)
            return;
        // directory_entry reuses the metadata returned by Windows enumeration.
        std::error_code failure;
        const auto type = it->symlink_status(failure).type();
        if (failure) {
            ++errors;
            continue;
        }
        const bool directory = type == std::filesystem::file_type::directory;
        if (!directory && type != std::filesystem::file_type::regular)
            continue;
#ifdef Q_OS_WIN
        if (directory) {
            // Skip mount points and redirects even when they are not symbolic links.
            const auto attributes = GetFileAttributesW(it->path().c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES) {
                ++errors;
                continue;
            }
            if (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
                continue;
        }
#endif
        auto node = std::make_unique<SpaceNode>();
        node->name = QFileInfo(it->path()).fileName();
        node->parent = &folder;
        node->directory = directory;
        if (directory)
            collect(*node, QFileInfo(it->path()).absoluteFilePath(), cancel, errors);
        else {
            const auto bytes = it->file_size(failure);
            if (failure) {
                ++errors;
                continue;
            }
            node->bytes = qint64(bytes);
        }
        if (node->bytes > 0)
            folder.children.push_back(std::move(node));
    }
    if (error)
        ++errors;
    if (cancel)
        return;
    std::sort(folder.children.begin(), folder.children.end(), [](const auto &a, const auto &b) {
        return a->bytes != b->bytes ? a->bytes > b->bytes : a->name < b->name;
    });
    for (auto &child : folder.children) {
        folder.bytes += child->bytes;
        child->cumulative = folder.bytes;
    }
}

} // namespace

void SpaceTree::scan(const QString &path, const std::atomic_bool &cancel)
{
    root.name = QDir(path).absolutePath();
    root.directory = true;
    const QStorageInfo storage(root.name);
    if (storage.isReady() && storage.bytesTotal() > 0) {
        volume = QDir::cleanPath(storage.rootPath());
        capacity = storage.bytesTotal();
        free = qBound<qint64>(0, storage.bytesFree(), capacity);
    }
#ifdef Q_OS_WIN
    // QStorageInfo may not recognize a substituted drive as a volume.
    if (!capacity) {
        ULARGE_INTEGER total{}, available{};
        const auto native = QDir::toNativeSeparators(root.name);
        if (GetDiskFreeSpaceExW(qUtf16Printable(native), nullptr, &total, &available)) {
            volume = root.name.section(u'/', 0, 3);
            if (root.name.size() >= 3 && root.name[1] == u':')
                volume = root.name.left(3);
            capacity = qint64(total.QuadPart);
            free = qBound<qint64>(0, qint64(available.QuadPart), capacity);
        }
    }
#endif
    collect(root, root.name, cancel, errors);
}
