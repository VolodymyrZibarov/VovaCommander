#pragma once

#include <QMainWindow>

class FilePanel;

class CommanderWindow final : public QMainWindow
{
public:
    CommanderWindow();
    void focusActivePanel();

private:
    void setActivePanel(FilePanel *panel);

    FilePanel *leftPanel_;
    FilePanel *rightPanel_;
    FilePanel *activePanel_ = nullptr;
};
