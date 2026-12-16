#pragma once

#include <QFileInfo>
#include <QList>
#include <QWidget>

class QFileSystemModel;
class QLineEdit;
class QModelIndex;
class QToolButton;
class QTreeView;

class FilePanel final : public QWidget
{
    Q_OBJECT

public:
    explicit FilePanel(const QString &name, QWidget *parent = nullptr);
    void setActive(bool active);
    void focusList();
    QString directory() const;
    QList<QFileInfo> selectedItems() const;

signals:
    void selectionChanged();
    void commandTextEntered(const QString &text);

private:
    bool eventFilter(QObject *object, QEvent *event) override;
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
