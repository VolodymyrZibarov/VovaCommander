#pragma once

#include "FileTransfer.h"
#include "NetworkTask.h"

#include <QMutex>
#include <QSet>

class FileConflicts;

namespace FileOperations {

struct Progress
{
    QString fileName;
    qint64 fileSize = 0;
    qint64 fileBytes = 0;
    qint64 completedFiles = 0;
    qint64 totalFiles = 0;
    qint64 completedBytes = 0;
    qint64 totalBytes = 0;
    qint64 transferredBytes = 0;
    bool preparing = true;
    bool fileFinished = false;
    bool fileBusy = false;
};

class TransferProgress
{
public:
    explicit TransferProgress(bool trackRemovals = false) : trackRemovals(trackRemovals) {}
    const bool trackRemovals;

    void completeItem(const QString &path)
    {
        const QMutexLocker lock(&mutex_);
        completed_.insert(path);
    }

    QSet<QString> takeCompleted()
    {
        const QMutexLocker lock(&mutex_);
        return std::exchange(completed_, {});
    }

    Progress snapshot()
    {
        const QMutexLocker lock(&mutex_);
        return progress_;
    }

    template <typename Change>
    void update(const Change &change)
    {
        const QMutexLocker lock(&mutex_);
        change(progress_);
    }

private:
    QMutex mutex_;
    Progress progress_;
    QSet<QString> completed_;
};

FileTransferResult runTransfer(const QList<QFileInfo> &items, const QString &source, const QString &destination,
                               const QString &targetName, TransferMode mode,
                               TransferProgress &progress, FileConflicts &conflicts, const CancellationCheck &canceled,
                               const ZipSource *archive = nullptr);

QStringList runRemoval(const QList<QFileInfo> &items, bool permanently, TransferProgress &progress,
                       FileConflicts &conflicts, const CancellationCheck &canceled);

} // namespace FileOperations
