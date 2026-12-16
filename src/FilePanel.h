#pragma once

#include <QFileInfo>
#include <QList>
#include <QStringList>
#include <QWidget>

class QFileSystemModel;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QModelIndex;
class PanelFileModel;
class QStackedWidget;
class QToolButton;
class QTreeView;

class FilePanel final : public QWidget
{
    Q_OBJECT

public:
    explicit FilePanel(const QString &name, QWidget *parent = nullptr);
    void setActive(bool active);
    void focusList();
    void showDriveMenu();
    QString directory() const;
    QList<QFileInfo> selectedItems() const;

signals:
    void selectionChanged();
    void commandTextEntered(const QString &text);

private:
    bool eventFilter(QObject *object, QEvent *event) override;
    void editPath();
    void refreshDriveButtons();
    void updateDriveButtons();
    void updateFilterSelection();
    void closeFilter();
    bool openDirectory(const QString &path);
    void openItem(const QModelIndex &index);
    void goUp();

    QLabel *pathLabel_;
    QLineEdit *pathEdit_;
    QStackedWidget *pathStack_;
    QLineEdit *filterEdit_;
    QToolButton *upButton_;
    QHBoxLayout *driveBar_;
    QStringList drives_;
    QList<QToolButton *> driveButtons_;
    QTreeView *view_;
    QFileSystemModel *model_;
    PanelFileModel *filteredModel_;
    QString directory_;
};
