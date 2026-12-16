#pragma once

#include <QFileInfo>
#include <QList>
#include <QStringList>

#include <functional>

class QWidget;

struct FileTransferResult
{
    bool validDestination = true;
    QStringList failures;
};

void startFileTransfer(QWidget *owner, const QList<QFileInfo> &items, const QString &source,
                       const QString &destination, bool move,
                       std::function<void(const FileTransferResult &)> report,
                       std::function<void()> finished);
