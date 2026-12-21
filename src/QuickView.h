#pragma once

#include <QWidget>

class QFileInfo;
class QLabel;
class QPlainTextEdit;
template <typename T> class QFutureWatcher;

class QuickView final : public QWidget
{
public:
    explicit QuickView(QWidget *parent = nullptr);
    ~QuickView() override;
    void showItem(const QFileInfo &item);
    void cancel();

private:
    bool eventFilter(QObject *object, QEvent *event) override;
    void colorFolderSize();

    bool folder_ = false;
    QLabel *path_;
    QPlainTextEdit *content_;
    QFutureWatcher<QString> *pending_ = nullptr;
    QString currentPath_;
};
