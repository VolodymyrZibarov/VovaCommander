#pragma once

#include <QFileInfo>
#include <functional>

class QWidget;

QString fileAttributeText(const QString &path);
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
void changeFileAttributes(QWidget *owner, const QFileInfoList &items, std::function<void()> refresh);
#endif
