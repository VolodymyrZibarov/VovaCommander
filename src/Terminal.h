#pragma once

#include <QString>

bool openTerminal(const QString &directory, const QString &program = {});
bool startShellCommand(const QString &command, const QString &directory);
