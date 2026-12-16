#pragma once

#include "NetworkTask.h"

#include <QPointer>

#include <optional>

enum class FileConflictAction { KeepName, Overwrite, Skip, RenameIncoming, RenameExisting, Abort };

struct FileTarget
{
    QString path;
    FileConflictAction action = FileConflictAction::KeepName;
    QString error;
};

class FileConflicts
{
public:
    explicit FileConflicts(QWidget *owner);
    FileTarget resolve(const QString &source, const QString &destination, bool batch, const CancellationCheck &canceled);
    bool aborted() const { return aborted_; }

private:
    QPointer<QWidget> owner_;
    std::optional<FileConflictAction> remembered_;
    bool aborted_ = false;
};

QString availableFileName(const QString &path);
bool hasFileSystemEntry(const QString &path);
