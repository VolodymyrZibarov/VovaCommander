#pragma once

#include <QString>

class QFileInfo;
class QWidget;

namespace FilePrograms {

void configure(QWidget *parent);
bool openEditor(const QFileInfo &file);
bool openAssociatedFile(const QString &path);
QString configuredEditor();
QString automaticEditor();
QString terminalProgram();

}
