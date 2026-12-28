#include "OperationQueue.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QScreen>
#include <QTextDocument>
#include <QTimer>
#include <QTreeWidget>

OperationQueue::OperationQueue(QWidget *parent)
    : QWidget(parent, Qt::Window), list_(new QTreeWidget), status_(new QLabel),
      pause_(new QPushButton), cancel_(new QPushButton(QStringLiteral("Cancel current"))),
      clear_(new QPushButton(QStringLiteral("Clear waiting")))
{
    setWindowTitle(QStringLiteral("Operations queue"));
    setAttribute(Qt::WA_ShowWithoutActivating);
    resize(600, 300);
    auto *layout = new QVBoxLayout(this);
    list_->setHeaderLabels({"Status", "Operation", "Source", "Destination"});
    list_->setRootIsDecorated(false);
    list_->setAlternatingRowColors(true);
    list_->setTextElideMode(Qt::ElideMiddle);
    list_->header()->setMinimumSectionSize(fontMetrics().horizontalAdvance("Running") + 24);
    list_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    list_->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    list_->header()->setSectionResizeMode(2, QHeaderView::Stretch);
    list_->header()->setSectionResizeMode(3, QHeaderView::Stretch);
    layout->addWidget(list_, 1);
    status_->setTextFormat(Qt::PlainText);
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(status_);
    progress_ = new QVBoxLayout;
    layout->addLayout(progress_);
    auto *row = new QHBoxLayout;
    layout->addLayout(row);
    row->addStretch();
    row->addWidget(pause_);
    row->addWidget(cancel_);
    row->addWidget(clear_);
    connect(pause_, &QPushButton::clicked, this, [this] {
        if (current_)
            current_->paused = !current_->paused;
        refresh();
    });
    connect(cancel_, &QPushButton::clicked, this, [this] {
        if (current_ && current_->cancel)
            current_->cancel();
    });
    connect(clear_, &QPushButton::clicked, this, [this] {
        pending_.clear();
        while (list_->topLevelItemCount() > 1)
            delete list_->takeTopLevelItem(list_->topLevelItemCount() - 1);
        refresh();
    });
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &OperationQueue::refresh);
    timer->start(150);
    refresh();
}

void OperationQueue::submit(bool background, const QString &operation, const QString &source,
                            const QString &destination, Job job, std::function<void()> onQueued)
{
    auto *item = new QTreeWidgetItem(list_, {"Waiting", operation, source, destination});
    item->setToolTip(2, Qt::convertFromPlainText(source));
    item->setToolTip(3, Qt::convertFromPlainText(destination));
    if ((background || current_) && onQueued)
        std::exchange(onQueued, {})();
    if (current_) {
        pending_.enqueue(std::move(job));
        announced_ = false;
        refresh();
        return;
    }
    start(background, std::move(job), std::move(onQueued));
}

void OperationQueue::start(bool background, Job job, std::function<void()> onQueued)
{
    current_ = std::make_shared<OperationState>();
    current_->background = background;
    current_->queueProgress = progress_;
    current_->onQueued = std::move(onQueued);
    job(current_, [this] {
        delete list_->takeTopLevelItem(0);
        current_.reset();
        if (!pending_.isEmpty())
            start(true, pending_.dequeue());
        else {
            announced_ = false;
            hide();
            refresh();
        }
    });
    refresh();
}

void OperationQueue::refresh()
{
    const bool paused = current_ && current_->paused;
    const QString text = current_ ? current_->progress : QStringLiteral("No operations in the queue.");
    status_->setVisible(progress_->isEmpty());
    if (progress_->isEmpty() && status_->text() != text) {
        status_->setText(text);
        status_->setToolTip(Qt::convertFromPlainText(text));
    }
    pause_->setText(paused ? QStringLiteral("Resume") : QStringLiteral("Pause"));
    pause_->setEnabled(busy());
    cancel_->setEnabled(current_ && current_->cancel);
    clear_->setEnabled(!pending_.isEmpty());
    if (!current_)
        return;
    list_->topLevelItem(0)->setText(0, paused ? QStringLiteral("Paused") : QStringLiteral("Running"));
    // F2 may move an already running foreground operation into the queue.
    if (!announced_ && (current_->background || !pending_.isEmpty())) {
        announced_ = true;
        if (!isVisible())
            move((parentWidget() ? parentWidget()->screen() : screen())->availableGeometry().topLeft());
        show();
        if (parentWidget() && !QApplication::activeModalWidget())
            parentWidget()->activateWindow();
    }
}
