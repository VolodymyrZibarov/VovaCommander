#pragma once

#include <QDateTime>
#include <QString>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

struct SpaceNode
{
    QString name;
    QDateTime modified;
    SpaceNode *parent = nullptr;
    bool directory = false;
    bool removed = false;
    quint8 ageBand = 0;
    quint32 shade = 0;
    int blockSize = 4096;
    qint64 bytes = 0; // Allocated bytes determine the map area.
    qint64 logicalBytes = 0;
    qint64 removedBytes = 0;
    qint64 cumulative = 0;
    std::vector<std::unique_ptr<SpaceNode>> children;

    bool showAllocation() const
    {
        const int threshold = directory ? qMax(blockSize, 1024 * 1024) : blockSize;
        // Round 5% up to a whole byte without multiplying large sizes.
        const qint64 fivePercent = logicalBytes / 20 + (logicalBytes % 20 != 0);
        return qAbs(bytes - logicalBytes) >= qMax<qint64>(threshold, fivePercent);
    }
    QString path() const;
    void markRemoved();
    bool gone() const;
};

// The UI can sample these fields while the worker owns the unfinished tree.
struct SpaceScanProgress
{
    std::atomic<qint64> files{0}, folders{0}, bytes{0}, driveUsed{0};
    mutable std::mutex mutex;
    QString directory;

    void enter(const QString &path)
    {
        std::lock_guard lock(mutex);
        directory = path;
    }
};

struct SpaceTree
{
    using Now = std::function<std::chrono::steady_clock::time_point()>;
    struct Totals {
        QString path;
        qint64 files, folders, bytes;
    };

    std::vector<Totals> slowFolders;
    SpaceScanProgress progress;
    SpaceNode root;
    QString volume;
    qint64 capacity = 0;
    qint64 free = 0;
    int errors = 0;

    bool wholeDrive() const;
    qint64 unknown() const;
    void scan(const QString &path, const std::atomic_bool &cancel,
              const Now &now = std::chrono::steady_clock::now);
};
