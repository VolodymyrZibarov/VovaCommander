#pragma once

#include <QWidget>
#include <QHash>

class QHBoxLayout;
class QToolButton;

class DriveBar final : public QWidget
{
    Q_OBJECT
public:
    explicit DriveBar(QWidget *parent);
    void setDirectory(const QString &directory);
    void showMenu();

signals:
    void driveRequested(const QString &path);

private:
    void refresh();
    void requestLabel(const QString &path, QToolButton *button);
    void updateButtons();

    QHBoxLayout *row_;
    QString directory_;
    QStringList drives_;
    QHash<QString, QToolButton *> buttons_;
};
