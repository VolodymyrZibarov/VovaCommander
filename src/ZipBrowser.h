#pragma once

#include <QFileInfo>
#include <QStringList>

class QWidget;
class OperationQueue;

bool safeArchivePath(const QString &path);
void browseZip(QWidget *owner, const QFileInfo &archive, const QString &destination, OperationQueue *queue);
