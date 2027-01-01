#pragma once

#include "NetworkTask.h"

#include <QFileInfo>
#include <QList>

class FilePanel;

struct SearchSession
{
    QString mask = QStringLiteral("*");
    QString text;
    QList<QFileInfo> matches;
    DetailsByPath details;
};

void findFiles(FilePanel *panel, SearchSession &session);
