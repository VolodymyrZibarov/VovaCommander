#pragma once

#include <QWidget>

class QFileSystemModel;
class QLineEdit;
class QModelIndex;
class QToolButton;
class QTreeView;

class FilePanel final : public QWidget
{
public:
    explicit FilePanel(const QString &name, QWidget *parent = nullptr);
    void setActive(bool active);
    void focusList();

private:
    bool openDirectory(const QString &path);
    void openItem(const QModelIndex &index);
    void goUp();
    void showDrives();

    QLineEdit *pathEdit_;
    QToolButton *upButton_;
    QToolButton *drivesButton_;
    QTreeView *view_;
    QFileSystemModel *model_;
    QString directory_;
};
