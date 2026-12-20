#pragma once

#include <QQueue>
#include <QSet>
#include <QWidget>
#include <atomic>
#include <functional>
#include <memory>

class QLabel;
class QPushButton;

struct OperationState
{
    std::atomic_bool paused = false;
    // The remaining fields are accessed only by the GUI thread.
    bool background = false;
    QString progress;
    std::function<void()> cancel;
    std::function<void(const QSet<QString> &)> itemsCompleted;
    std::function<void()> releasePanels;
};

class OperationQueue final : public QWidget
{
public:
    using Job = std::function<void(std::shared_ptr<OperationState>, std::function<void()>)>;
    explicit OperationQueue(QWidget *parent);
    void submit(bool background, Job job);
    bool busy() const { return bool(current_); }

private:
    void refresh();
    QQueue<Job> pending_;
    std::shared_ptr<OperationState> current_;
    QLabel *status_;
    QPushButton *pause_;
    QPushButton *clear_;
};
