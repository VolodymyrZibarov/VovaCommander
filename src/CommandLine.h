#pragma once

#include <QWidget>

class QLineEdit;
class QPushButton;

class CommandLine final : public QWidget
{
    Q_OBJECT

public:
    explicit CommandLine(QWidget *parent = nullptr);
    void typeText(const QString &text);
    void acceptCommand();

signals:
    void runRequested(const QString &command);
    void returnToPanelRequested();

private:
    QLineEdit *input_;
    QPushButton *run_;
};
