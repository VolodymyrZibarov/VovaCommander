#pragma once

#include <QFileInfo>
#include <QHash>
#include <QStringList>
#include <functional>

class FilePanel;

struct RenamePattern
{
    QString name = QStringLiteral("[N]");
    QString extension = QStringLiteral("[E]");
    QString find;
    QString replacement;
    int first = 1;
    int step = 1;
    int digits = 1;
    enum Case { Preserve, Upper, Lower } letterCase = Preserve;

    QString expand(const QFileInfo &item, qsizetype index) const;
};

QString applyNames(const QList<QFileInfo> &items, const QStringList &names,
                   const std::function<bool()> &stop = {});
// Keys are original absolute paths. Values are new names within the same parent.
struct RenamedItems
{
    QHash<QString, QString> names;
    bool includesFolders = false;

    void add(const QFileInfo &item, const QString &name);
    QString updatedPath(const QString &path) const;
    bool update(QFileInfo &item) const;
};

RenamedItems multiRename(FilePanel *panel);
