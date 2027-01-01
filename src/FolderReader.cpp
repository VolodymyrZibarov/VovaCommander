#include "FolderReader.h"

#include "FileNames.h"

QString FolderReader::open(const QString &path)
{
    path_ = path;
    error_.clear();
    listing_.reset();
    index_ = 0;
    child_ = {};
    started_ = false;
    if (listsInOneRequest(path)) {
        listing_ = readShareFolder(path, canceled_);
        error_ = listing_->error;
        return error_;
    }
    std::error_code error;
    child_ = std::filesystem::directory_iterator(QFileInfo(path).filesystemAbsoluteFilePath(), error);
    if (error) {
        child_ = {};
        error_ = QString::fromLocal8Bit(error.message());
    }
    return error_;
}

bool FolderReader::next()
{
    while (!canceled_()) {
        if (listing_) {
            if (index_ == listing_->entries.size())
                return false;
            const auto &entry = listing_->entries.at(index_++);
            item_ = FolderItem(QFileInfo(path_ + u'/' + entry.name), entry.details);
        } else {
            const std::filesystem::directory_iterator end;
            if (child_ == end)
                return false;
            if (started_) {
                std::error_code error;
                child_.increment(error);
                if (error) {
                    child_ = {};
                    error_ = QString::fromLocal8Bit(error.message());
                }
                if (child_ == end)
                    return false;
            }
            started_ = true;
            item_ = FolderItem(QFileInfo(child_->path()));
        }
        if (!skipUnwanted_ || !isUnwantedSystemEntry(item_.info().fileName()))
            return true;
    }
    return false;
}

QList<FolderItem> examineItems(const QList<QFileInfo> &items, const CancellationCheck &canceled)
{
    QHash<QString, int> folders;
    for (const auto &item : items) {
        if (listsInOneRequest(item.absoluteFilePath()))
            ++folders[item.absolutePath()];
    }
    DetailsByPath known;
    for (auto folder = folders.cbegin(); folder != folders.cend() && !canceled(); ++folder) {
        if (folder.value() < 3)
            continue;
        const auto listing = readShareFolder(folder.key(), canceled);
        for (const auto &entry : listing.entries)
            known.insert(folder.key() + u'/' + entry.name, entry.details);
    }
    QList<FolderItem> result;
    for (QFileInfo item : items) {
        item.refresh();
        const auto details = known.constFind(item.absoluteFilePath());
        result.append(details == known.cend() ? FolderItem(item) : FolderItem(item, *details));
    }
    return result;
}
