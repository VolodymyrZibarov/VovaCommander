#pragma once

#include "ZipReader.h"
#include <QFileInfo>
#include <QSet>
#include <memory>

class QWidget;
class QTemporaryDir;

bool safeArchivePath(const QString &path);

class ZipBrowser
{
public:
    struct Entry {
        QString name;
        bool folder;
        qint64 size;
    };

    static std::unique_ptr<ZipBrowser> open(QWidget *owner, const QString &path);
    QString currentPath() const { return archive_ + u'/' + prefix_; }
    ZipSource source() const { return {archive_, prefix_, members_}; }
    int skipped() const { return skipped_; }
    bool atRoot() const { return prefix_.isEmpty(); }
    void enter(const QString &name) { prefix_ += name + u'/'; }
    QString up();
    QList<Entry> children() const;
    std::shared_ptr<QTemporaryDir> extract(QWidget *owner, QList<QFileInfo> &items) const;

private:
    int skipped_ = 0;
    QString archive_;
    QString prefix_;
    QList<ZipMember> members_;
};
