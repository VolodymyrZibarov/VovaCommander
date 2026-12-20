#pragma once

#include <QString>

#include <functional>

struct DirectoryStats
{
    qint64 folders = 0;
    qint64 files = 0;
    qint64 bytes = 0;
    bool incomplete = false;
    bool externalLinks = false;
};

enum class ScanLinks { Skip, DetectExternal, FollowExternal };

DirectoryStats scanDirectory(const QString &path, const std::function<bool()> &canceled,
                             ScanLinks links = ScanLinks::Skip,
                             const std::function<void(const DirectoryStats &)> &progress = {},
                             const std::function<void(const QString &)> &unreadable = {});
