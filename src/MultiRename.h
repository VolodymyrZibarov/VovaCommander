#pragma once

#include <QFileInfo>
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
void multiRename(FilePanel *panel);
