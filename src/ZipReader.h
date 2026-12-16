#pragma once

#include <QList>
#include <QString>
#include <atomic>

struct ZipMember {
    QString path;
    bool directory;
    qint64 size;
    quint32 index;
    quint32 crc;
};

// An empty result means success. Extraction writes only numeric filenames
// into a private staging directory, never paths supplied by the ZIP.
QString listZip(const QString &path, QList<ZipMember> &members, const std::atomic_bool &cancel);
QString extractZip(const QString &path, const QList<ZipMember> &files, const QString &stage,
                   const std::atomic_bool &cancel);
