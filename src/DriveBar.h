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
#ifdef Q_OS_LINUX
    static QString mountForPath(const QString &path);
#endif

signals:
#ifdef Q_OS_LINUX
    void homeRequested();
#endif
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
