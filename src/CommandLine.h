#pragma once

#include <QProcess>
#include <QStringConverter>
#include <QWidget>

class QLineEdit;
class QPlainTextEdit;
class QPushButton;

class CommandLine final : public QWidget
{
    Q_OBJECT

public:
    explicit CommandLine(QWidget *parent = nullptr);
    void typeText(const QString &text);
    void execute(const QString &directory);

signals:
    void runRequested();
    void returnToPanelRequested();

private:
    void readOutput();

    QLineEdit *input_;
    QPlainTextEdit *output_;
    QPushButton *run_;
    QPushButton *outputToggle_;
    QProcess process_;
    QStringDecoder decoder_{QStringConverter::System};
};
