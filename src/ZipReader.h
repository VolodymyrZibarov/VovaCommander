#pragma once

#include <QList>
#include <QString>
#include <atomic>
#include <functional>
#include <memory>

struct ZipMember {
    QString path;
    bool directory;
    qint64 size;
    quint32 index;
    quint32 crc;
};

// Snapshot of the safe directory entries at the time F5 was requested.
struct ZipSource {
    QString path;
    QString prefix;
    QList<ZipMember> members;
};

class ZipReader
{
public:
    ZipReader(const QString &path, std::function<bool()> canceled);
    ~ZipReader();
    QString open();
    QString list(QList<ZipMember> &members);
    QString extract(const ZipMember &file, const QString &outputPath,
                    const std::function<void(qint64)> &progress = {});

private:
    struct Reader;
    std::unique_ptr<Reader> reader_;
};

// Open and clipboard operations need individual local files in private temporary storage.
QString listZip(const QString &path, QList<ZipMember> &members, const std::atomic_bool &cancel);
QString extractZip(const QString &path, const QList<ZipMember> &files, const QString &stage,
                   const std::atomic_bool &cancel);
