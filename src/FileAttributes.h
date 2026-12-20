#pragma once

#include <QFileInfo>
#include <functional>

class QWidget;

#ifdef Q_OS_WIN
QString fileAttributeText(const QString &path);
void changeFileAttributes(QWidget *owner, const QFileInfoList &items, std::function<void()> refresh);
#endif
