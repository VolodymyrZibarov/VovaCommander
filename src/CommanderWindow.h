#pragma once

#include <QMainWindow>

class FilePanel;
class QAction;
class CommandLine;
class QLabel;

class CommanderWindow final : public QMainWindow
{
public:
    CommanderWindow();
    void focusActivePanel();

private:
    void setActivePanel(FilePanel *panel);
    void updateActions();
    void transferFiles(bool move);
    void renameItem();
    void openSelectedFile(bool edit);
    void createAndEditFile();
    void copySelectedPaths();
    void showShortcuts();
    void createFolder();
    void trashItems();

    FilePanel *leftPanel_;
    FilePanel *rightPanel_;
    FilePanel *activePanel_ = nullptr;
    CommandLine *commandLine_;
    QLabel *selectionSummary_;
    QAction *renameAction_;
    QAction *viewAction_;
    QAction *editAction_;
    QAction *copyAction_;
    QAction *moveAction_;
    QAction *trashAction_;
};
