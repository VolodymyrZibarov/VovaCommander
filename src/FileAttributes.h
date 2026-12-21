#pragma once

#include <QFileInfo>
#include <functional>

class QWidget;

QString fileAttributeText(const QString &path);
#ifdef Q_OS_WIN
void changeFileAttributes(QWidget *owner, const QFileInfoList &items, std::function<void()> refresh);
#endif
