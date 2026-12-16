#pragma once

#include <QFileInfo>

class QWidget;

bool canCompareFiles(const QFileInfoList &files);
void compareFiles(QWidget *owner, const QFileInfoList &files);
