#pragma once

#include <QString>

#ifdef Q_OS_WIN
QString windowsCommandProcessor();
#endif

bool openTerminal(const QString &directory);
