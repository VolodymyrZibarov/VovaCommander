#pragma once

#include <QQueue>
#include <QSet>
#include <QWidget>
#include <atomic>
#include <functional>
#include <memory>

class QVBoxLayout;
class QLabel;
class QPushButton;
class QTreeWidget;

struct OperationState
{
    std::atomic_bool paused = false;
    // The remaining fields are accessed only by the GUI thread.
    bool background = false;
    QString progress;
    QVBoxLayout *queueProgress = nullptr;
    std::function<void()> onQueued;
    std::function<void()> cancel;
    std::function<void(const QSet<QString> &, bool background)> itemsCompleted;
    std::function<void()> releasePanels;
};

class OperationQueue final : public QWidget
{
    Q_OBJECT
public:
    using Job = std::function<void(std::shared_ptr<OperationState>, std::function<void()>)>;
    explicit OperationQueue(QWidget *parent);
    void submit(bool background, const QString &operation, const QString &source,
                const QString &destination, Job job, std::function<void()> onQueued = {});
    bool busy() const { return bool(current_); }

private:
    void start(bool background, Job job, std::function<void()> onQueued = {});
    void refresh();
    QQueue<Job> pending_;
    std::shared_ptr<OperationState> current_;
    bool announced_ = false;
    QTreeWidget *list_;
    QLabel *status_;
    QVBoxLayout *progress_;
    QPushButton *pause_;
    QPushButton *cancel_;
    QPushButton *clear_;
};
