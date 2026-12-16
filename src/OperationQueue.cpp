#include "OperationQueue.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>

OperationQueue::OperationQueue(QWidget *parent)
    : QWidget(parent), status_(new QLabel), pause_(new QPushButton), clear_(new QPushButton(QStringLiteral("Clear waiting")))
{
    auto *row = new QHBoxLayout(this);
    row->setContentsMargins(2, 0, 2, 0);
    row->setSpacing(3);
    status_->setTextFormat(Qt::PlainText);
    status_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    row->addWidget(status_, 1);
    row->addWidget(pause_);
    auto *cancel = new QPushButton(QStringLiteral("Cancel current"));
    row->addWidget(cancel);
    row->addWidget(clear_);
    connect(pause_, &QPushButton::clicked, this, [this] {
        if (current_)
            current_->paused = !current_->paused;
        refresh();
    });
    connect(cancel, &QPushButton::clicked, this, [this] {
        if (current_ && current_->cancel)
            current_->cancel();
    });
    connect(clear_, &QPushButton::clicked, this, [this] { pending_.clear(); refresh(); });
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &OperationQueue::refresh);
    timer->start(150);
    hide();
}

void OperationQueue::submit(bool background, Job job)
{
    if (current_) {
        pending_.enqueue(std::move(job));
        refresh();
        return;
    }
    current_ = std::make_shared<OperationState>();
    current_->background = background;
    job(current_, [this] {
        current_.reset();
        if (!pending_.isEmpty())
            submit(true, pending_.dequeue());
        else
            refresh();
    });
    refresh();
}

void OperationQueue::refresh()
{
    if (!current_ || (!current_->background && pending_.isEmpty())) {
        hide();
        return;
    }
    const QString text = QStringLiteral("Waiting: %1    %2").arg(pending_.size()).arg(current_->progress);
    status_->setText(text);
    status_->setToolTip(text);
    pause_->setText(current_->paused ? QStringLiteral("Resume") : QStringLiteral("Pause"));
    clear_->setEnabled(!pending_.isEmpty());
    show();
}
