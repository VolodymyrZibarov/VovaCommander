#pragma once

#include <QString>

class QFileInfo;
class QWidget;

namespace FilePrograms {

enum class Mode { View, Edit };

void configure(QWidget *parent);
bool open(const QFileInfo &file, Mode mode);
bool openAssociatedFile(const QString &path);
QString configuredProgram(Mode mode);
QString terminalProgram();

}
