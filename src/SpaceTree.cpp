#include "SpaceTree.h"
#include "TextColors.h"
#include "FolderReader.h"
#include "UserSettings.h"

#include <QDateTime>
#include <QDir>
#include <chrono>
#include <QFileInfo>
#include <QStorageInfo>
#include <algorithm>
#include <filesystem>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <QHash>
#include <sys/stat.h>
#include <sys/statvfs.h>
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

struct ScanMetadata
{
    enum Result { Include, Skip, Error };
    QDateTime now = QDateTime::currentDateTime();

    Result read(const ItemDetails &details, SpaceNode &node)
    {
        node.directory = details.folder;
        if (!node.directory && !details.file)
            return Skip;
        node.modified = details.modified;
        if (!node.directory) {
            node.logicalBytes = details.size;
            node.bytes = details.allocated;
        }
        return Include;
    }

#ifdef Q_OS_WIN
    using FileTime = std::filesystem::file_time_type;
    // C++17 file clocks can have a different epoch. Round the epoch offset,
    // not the file time, so sampling jitter cannot shift whole-second timestamps.
    std::chrono::seconds offset = std::chrono::round<std::chrono::seconds>(
        std::chrono::milliseconds(now.toMSecsSinceEpoch()) -
        std::chrono::duration_cast<std::chrono::milliseconds>(FileTime::clock::now().time_since_epoch()));

    Result read(const std::filesystem::directory_entry &entry, SpaceNode &node)
    {
        const auto path = entry.path().c_str();
        const auto attributes = GetFileAttributesW(path);
        if (attributes == INVALID_FILE_ATTRIBUTES)
            return Error;
        if (attributes & FILE_ATTRIBUTE_REPARSE_POINT)
            return Skip; // Skip redirects, including junctions.

        std::error_code failure;
        const auto modified = entry.last_write_time(failure);
        if (!failure) {
            const auto ms = std::chrono::floor<std::chrono::milliseconds>(modified.time_since_epoch());
            node.modified = QDateTime::fromMSecsSinceEpoch((ms + offset).count());
        }
        node.directory = attributes & FILE_ATTRIBUTE_DIRECTORY;
        if (node.directory)
            return Include;
        node.logicalBytes = entry.file_size(failure);
        if (failure)
            return Error;
        if (attributes & (FILE_ATTRIBUTE_SPARSE_FILE | FILE_ATTRIBUTE_COMPRESSED)) {
            DWORD high = 0;
            SetLastError(ERROR_SUCCESS);
            const DWORD low = GetCompressedFileSizeW(path, &high);
            if (low == INVALID_FILE_SIZE && GetLastError() != ERROR_SUCCESS)
                return Error;
            node.bytes = (qint64(high) << 32) | low;
            return Include;
        }

        // GetCompressedFileSizeW returns logical length for ordinary files.
        const auto handle = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                        nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            return Error;
        FILE_STANDARD_INFO info{};
        const bool ok = GetFileInformationByHandleEx(handle, FileStandardInfo, &info, sizeof(info));
        CloseHandle(handle);
        node.bytes = info.AllocationSize.QuadPart;
        return ok ? Include : Error;
    }
#else
    QHash<dev_t, int> blockSizes;

    Result read(const std::filesystem::directory_entry &entry, SpaceNode &node)
    {
        const auto path = entry.path().c_str();
        struct stat info{};
        if (::lstat(path, &info) != 0)
            return Error;
        node.directory = S_ISDIR(info.st_mode);
        if (!node.directory && !S_ISREG(info.st_mode))
            return Skip;

        // st_blocks counts 512-byte units. The allocation block can be larger
        // and can change at a mount point within the scanned tree.
        auto &unit = blockSizes[info.st_dev];
        if (!unit) {
            struct statvfs fs{};
            unit = ::statvfs(path, &fs) == 0 && fs.f_frsize ? int(fs.f_frsize) : node.blockSize;
        }
        node.blockSize = unit;
        node.modified = QDateTime::fromMSecsSinceEpoch(qint64(info.st_mtim.tv_sec) * 1000
                                                       + info.st_mtim.tv_nsec / 1000000);
        if (!node.directory) {
            node.logicalBytes = info.st_size;
            node.bytes = qint64(info.st_blocks) * 512;
        }
        return Include;
    }
#endif
};

void collect(SpaceNode &folder, const QString &path, const std::atomic_bool &cancel,
             SpaceTree &tree, ScanMetadata &metadata, const SpaceTree::Now &now, bool skipUnwanted)
{
    const auto start = now();
    auto &progress = tree.progress;
    auto &errors = tree.errors;
    const auto initialFiles = progress.files.load();
    const auto initialFolders = progress.folders.load();
    const auto initialErrors = errors;
    progress.enter(path);
    FolderReader reader([&cancel] { return cancel.load(); }, skipUnwanted);
    reader.open(path);
    while (reader.next()) {
        const auto &item = reader.item();
        auto node = std::make_unique<SpaceNode>();
        node->blockSize = folder.blockSize;
        const auto result = item.details() ? metadata.read(*item.details(), *node) : metadata.read(reader.entry(), *node);
        if (result != ScanMetadata::Include) {
            if (result == ScanMetadata::Error)
                ++errors;
            continue;
        }
        if (!node->directory) {
            ++progress.files;
            if (!node->bytes)
                continue;
            progress.bytes += node->bytes;
            node->ageBand = node->modified.isValid() ? TextColors::modifiedBand(node->modified, metadata.now) : 6;
        }
        node->name = item.info().fileName();
        node->parent = &folder;
        node->shade = quint32(qHashMulti(0, folder.shade, node->name));
        if (node->directory) {
            ++progress.folders;
            collect(*node, item.info().absoluteFilePath(), cancel, tree, metadata, now, skipUnwanted);
            if (cancel)
                return;
            progress.enter(path);
        }
        if (node->bytes > 0)
            folder.children.push_back(std::move(node));
    }
    if (cancel)
        return;
    if (!reader.error().isEmpty())
        ++errors;
    std::sort(folder.children.begin(), folder.children.end(), [](const auto &a, const auto &b) {
        return a->bytes != b->bytes ? a->bytes > b->bytes : a->name < b->name;
    });
    for (auto &child : folder.children) {
        folder.bytes += child->bytes;
        folder.logicalBytes += child->logicalBytes;
        child->cumulative = folder.bytes;
    }

    // Depth-first traversal keeps each subtree's entries contiguous in the counters.
    if (now() - start > std::chrono::seconds(2)) {
        const auto files = progress.files.load() - initialFiles;
        const auto folders = progress.folders.load() - initialFolders;
        if (errors == initialErrors || files || folders)
            tree.slowFolders.push_back({path, files, folders, folder.bytes});
    }
}

} // namespace

void SpaceTree::scan(const QString &path, const std::atomic_bool &cancel, const Now &now)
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
    if (wholeDrive())
        progress.driveUsed = capacity - free;
    if (storage.blockSize() > 0)
        root.blockSize = storage.blockSize();
#ifdef Q_OS_WIN
    DWORD sectors, sectorBytes, freeClusters, clusters;
    const auto drive = QDir::toNativeSeparators(volume + (volume.endsWith(u'/') ? "" : "/"));
    if (!volume.isEmpty() && GetDiskFreeSpaceW(qUtf16Printable(drive), &sectors, &sectorBytes, &freeClusters, &clusters))
        root.blockSize = int(sectors * sectorBytes);
#endif
    ScanMetadata metadata;
    collect(root, root.name, cancel, *this, metadata, now, skipUnwantedSystemFilesEnabled());
}
