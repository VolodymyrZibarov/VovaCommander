#pragma once

#include <QCache>
#include <QFileSystemModel>
#include <QFutureWatcher>
#include <QIcon>
#include <QImage>
#include <QQueue>

class QTreeView;

void useGenericIcons(QFileSystemModel *model);

class WindowsFileIcons
{
public:
    explicit WindowsFileIcons(QTreeView *view);
    QIcon icon(const QModelIndex &index);
    void reset();

private:
    void loadNext();

    QTreeView *view_;
    QCache<QString, QIcon> icons_{512};
    QQueue<QPersistentModelIndex> pending_;
    bool busy_ = false;
    QFutureWatcher<QImage> worker_;
    QPersistentModelIndex current_;
    QString path_;
};
