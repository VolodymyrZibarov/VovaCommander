#pragma once

#include <QPointer>
#include <QStringList>
#include <QWidget>

class QCompleter;
class QLineEdit;
class QPushButton;
class QStringListModel;
class QTimer;
template <typename T> class QFutureWatcher;

class CommandLine final : public QWidget
{
    Q_OBJECT

public:
    explicit CommandLine(QWidget *parent = nullptr);
    ~CommandLine() override;
    void typeText(const QString &text);
    void acceptCommand(const QString &command);
    void setDirectory(const QString &directory);
    QString directoryCommandPath(const QString &command) const;

signals:
    void insertNameRequested();
    void runRequested(const QString &command);
    void returnToPanelRequested();

protected:
    bool eventFilter(QObject *object, QEvent *event) override;

private:
    void submitCommand();
    void saveHistory() const;
    void showHistory();
    void completePath(bool onTab);
    void showCompletions(const QStringList &choices);

    QLineEdit *input_;
    QPushButton *run_;
    QCompleter *completer_;
    QStringListModel *suggestions_;
    QTimer *saveTimer_;
    bool showingHistory_ = false;
    int completionTail_ = 0;
    QString directory_;
    QStringList history_;
    QPointer<QFutureWatcher<QStringList>> pathRequest_;
};
