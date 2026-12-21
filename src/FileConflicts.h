#pragma once

#include "NetworkTask.h"

#include <QPointer>

#include <optional>

enum class FileConflictAction { KeepName, Overwrite, Skip, RenameIncoming, RenameExisting, Abort, FollowLinks, CopyLinks, Proceed, Retry };
enum class ReadOnlyConflict { MoveSource, MoveDestination, CopyDestination, Delete, Trash };

struct FileTarget
{
    QString path;
    FileConflictAction action = FileConflictAction::KeepName;
    QString error;
    bool link = false;
};

class FileConflicts
{
public:
    FileConflicts(QWidget *owner, const QString &failureTitle);
    void fail(const QString &path, const QString &reason, const CancellationCheck &canceled);
    bool runWithRetry(const QString &path, const CancellationCheck &canceled,
                      const std::function<QString()> &attempt, const QString &destination = {});
    bool followLinks(const QString &path, const CancellationCheck &canceled);
    const QStringList &failures() const { return failures_; }
    FileTarget resolve(const QString &source, const QString &destination, bool batch, const CancellationCheck &canceled);
    bool confirmReadOnly(const QString &path, ReadOnlyConflict conflict, const CancellationCheck &canceled);
    void recordFailure(const QString &path, const QString &reason);
    bool aborted() const { return aborted_; }

private:
    bool handleFailure(const QString &path, const QString &reason, const CancellationCheck &canceled,
                       bool retryable, const QString &destination);
    QPointer<QWidget> owner_;
    std::optional<FileConflictAction> remembered_;
    QString failureTitle_;
    QStringList failures_;
    bool skipErrors_ = false;
    std::optional<bool> followLinks_;
    std::optional<bool> readOnlyDecision_;
    bool aborted_ = false;
};

QString availableFileName(const QString &path);
bool hasFileSystemEntry(const QString &path);
