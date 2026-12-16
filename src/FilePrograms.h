#pragma once

class QFileInfo;
class QWidget;

namespace FilePrograms {

enum class Mode { View, Edit };

void configure(QWidget *parent);
bool open(const QFileInfo &file, Mode mode);

}
