#pragma once

#include <QFileInfo>
#include <QList>
#include <QStringList>

#include <functional>
#include <memory>

struct OperationState;
struct ZipSource;

class QWidget;

struct FileTransferResult
{
    bool validDestination = true;
    QStringList failures;
};

void reportFailures(QWidget *parent, const QString &title, const QString &verb, const QStringList &failures);

void startFileTransfer(QWidget *owner, const QList<QFileInfo> &items, const QString &source,
                       const QString &destination, const QString &targetName, bool move,
                       std::function<void(const FileTransferResult &)> report,
                       std::function<void()> finished, std::shared_ptr<OperationState> state = {},
                       std::shared_ptr<const ZipSource> archive = {});
void startFileRemoval(QWidget *owner, const QList<QFileInfo> &items, bool permanently,
                      std::function<void(const QStringList &)> report, std::function<void()> finished, std::shared_ptr<OperationState> state = {});
