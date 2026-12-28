#pragma once

#include <QString>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

struct SpaceNode
{
    QString name;
    SpaceNode *parent = nullptr;
    bool directory = false;
    bool removed = false;
    quint8 ageBand = 0;
    quint32 shade = 0;
    qint64 bytes = 0;
    qint64 removedBytes = 0;
    qint64 cumulative = 0;
    std::vector<std::unique_ptr<SpaceNode>> children;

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
    SpaceScanProgress progress;
    SpaceNode root;
    QString volume;
    qint64 capacity = 0;
    qint64 free = 0;
    int errors = 0;

    bool wholeDrive() const;
    qint64 unknown() const;
    void scan(const QString &path, const std::atomic_bool &cancel);
};
