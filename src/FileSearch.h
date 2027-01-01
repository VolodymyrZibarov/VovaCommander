#pragma once

#include <QFileInfo>
#include <QList>

class FilePanel;

struct SearchSession
{
    QString mask = QStringLiteral("*");
    QString text;
    QList<QFileInfo> matches;
};

void findFiles(FilePanel *panel, SearchSession &session);
