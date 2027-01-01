#pragma once

#include "NetworkTask.h"

#include <QFileInfo>

#include <filesystem>
#include <optional>

// An item with the details its folder listing supplied. Without them, each question asks the file system.
class FolderItem
{
public:
    FolderItem(const QFileInfo &info = {}, const std::optional<ItemDetails> &details = {})
        : info_(info), details_(details) {}

    bool isLink() const { return !details_ && (info_.isSymLink() || info_.isJunction()); }
    bool isFolder() const { return details_ ? details_->folder : info_.isDir(); }
    bool isFile() const { return details_ ? details_->file : info_.isFile(); }
    bool exists() const { return details_ || info_.exists(); }
    qint64 size() const { return details_ ? details_->size : info_.size(); }
    QDateTime modified() const { return details_ ? details_->modified : info_.lastModified(); }
    const QFileInfo &info() const { return info_; }
    const std::optional<ItemDetails> &details() const { return details_; }

private:
    QFileInfo info_;
    std::optional<ItemDetails> details_;
};

// Reads one folder the fastest way its file system allows. Use it on a worker thread.
class FolderReader
{
public:
    explicit FolderReader(const CancellationCheck &canceled, bool skipUnwanted = false)
        : canceled_(canceled), skipUnwanted_(skipUnwanted) {}

    // Returns an error if the folder cannot be read. Items read before the error remain available.
    QString open(const QString &path);
    // Stops at the end, on an error or when canceled.
    bool next();
    const FolderItem &item() const { return item_; }
    // Valid for the current item if it has no details.
    const std::filesystem::directory_entry &entry() const { return *child_; }
    QString error() const { return error_; }

private:
    CancellationCheck canceled_;
    bool skipUnwanted_;
    QString path_;
    QString error_;
    FolderItem item_;
    std::optional<ShareFolder> listing_;
    qsizetype index_ = 0;
    std::filesystem::directory_iterator child_;
    bool started_ = false;
};

// Discards cached file information. Lists share folders that hold several of the items instead of examining each one.
QList<FolderItem> examineItems(const QList<QFileInfo> &items, const CancellationCheck &canceled);
