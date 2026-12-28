#include "FileOperations_p.h"
#include "OperationQueue.h"

#include "FileConflicts.h"
#include "FileSize.h"

#include <QApplication>
#include <QDialog>
#include <QElapsedTimer>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QThread>
#include <QTimer>
#include <QVBoxLayout>

#include <deque>
#include <memory>

using namespace FileOperations;

namespace {

class TransferDialog final : public QDialog
{
public:
    TransferDialog(QWidget *owner, const QString &title, const QString &countFormat,
                   std::shared_ptr<TransferProgress> progress, std::shared_ptr<OperationState> state)
        : QDialog(owner), progress_(std::move(progress)), state_(std::move(state)),
          fileLabel_(new QLabel(this)), fileBar_(new QProgressBar(this)),
          filesLabel_(new QLabel(this)), bytesLabel_(new ByteCountLabel(this)), totalBar_(new QProgressBar(this)),
          speedLabel_(new QLabel(this)), cancel_(new QPushButton(QStringLiteral("Cancel"), this)),
          countFormat_(countFormat)
    {
        setWindowTitle(title);
        setWindowModality(Qt::WindowModal);

        fileLabel_->setTextFormat(Qt::PlainText);
        fileLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        fileBar_->setAccessibleName(QStringLiteral("Current file progress"));
        totalBar_->setAccessibleName(QStringLiteral("Overall transfer progress"));
        auto *layout = new QVBoxLayout(this);
        details_ = new QWidget(this);
        auto *details = new QVBoxLayout(details_);
        details->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(details_);
        details->addWidget(fileLabel_);
        details->addWidget(fileBar_);
        details->addSpacing(8);
        details->addWidget(filesLabel_);
        details->addWidget(bytesLabel_);
        details->addWidget(totalBar_);
        details->addWidget(speedLabel_);
        auto *buttons = new QHBoxLayout;
        auto *queue = new QPushButton(QStringLiteral("F2 Queue"));
        queue->setShortcut(Qt::Key_F2);
        auto *pause = new QPushButton(QStringLiteral("Pause"));
        buttons->addWidget(queue);
        buttons->addStretch();
        buttons->addWidget(pause);
        buttons->addWidget(cancel_);
        layout->addLayout(buttons);
        connect(queue, &QPushButton::clicked, this, [this] {
            state_->background = true;
            hide();
            if (state_->onQueued)
                std::exchange(state_->onQueued, {})();
            releasePanels();
            showInQueue();
            if (parentWidget())
                parentWidget()->activateWindow();
        });
        connect(pause, &QPushButton::clicked, this, [this, pause] {
            state_->paused = !state_->paused;
            pause->setText(state_->paused ? QStringLiteral("Resume") : QStringLiteral("Pause"));
        });
        connect(cancel_, &QPushButton::clicked, this, &QDialog::reject);
        resize(500, sizeHint().height());

        if (state_->background)
            showInQueue();
        clock_.start();
        samples_.push_back({0, 0});
        refresh();
        auto *timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this] { refresh(); });
        timer->start(100);
    }

    void showInQueue()
    {
        if (state_->queueProgress) {
            state_->queueProgress->addWidget(details_);
            details_->show();
        }
    }

    void finish()
    {
        refresh();
        // Return the progress controls to their owner before the next job starts.
        if (details_->parentWidget() != this)
            details_->setParent(this);
        done(QDialog::Accepted);
        releasePanels();
    }

    void releasePanels()
    {
        if (state_->releasePanels)
            std::exchange(state_->releasePanels, {})();
    }

    void refresh()
    {
        if (state_->itemsCompleted) {
            const auto completed = progress_->takeCompleted();
            if (!completed.isEmpty())
                state_->itemsCompleted(completed, state_->background);
        }
        const Progress progress = progress_->snapshot();
        if (!cancel_->isEnabled())
            return;
        const qint64 total = progress.completedBytes + (progress.fileFinished ? 0 : progress.fileBytes);
        updateBar(fileBar_, progress.fileBytes, progress.fileSize, progress.preparing || progress.fileBusy,
                  progress.fileFinished);
        updateBar(totalBar_, total, progress.totalBytes, progress.preparing,
                  progress.totalFiles > 0 && progress.totalFiles == progress.completedFiles);

        const QString fileName = progress.preparing ? QStringLiteral("Collecting files…") : progress.fileName;
        fileLabel_->setText(fileLabel_->fontMetrics().elidedText(fileName, Qt::ElideMiddle, fileLabel_->width()));
        if (fileLabel_->toolTip() != fileName)
            fileLabel_->setToolTip(fileName);
        filesLabel_->setText(countFormat_.arg(formatByteCount(progress.completedFiles),
                                              formatByteCount(progress.totalFiles)));
        bytesLabel_->setCounts(QStringLiteral("Total size: "),
                               formatByteCount(total) + QStringLiteral(" / ") + formatByteCount(progress.totalBytes),
                               QStringLiteral(" bytes"));
        state_->progress = windowTitle() + QStringLiteral("   ") + filesLabel_->text()
            + QStringLiteral("   ") + fileName;
        speedLabel_->setText(QStringLiteral("Speed: %1 MB/s").arg(speed(progress.transferredBytes), 0, 'f', 1));
    }

    void reject() override
    {
        if (!cancel_->isEnabled())
            return;
        cancel_->setEnabled(false);
        fileLabel_->setText(QStringLiteral("Canceling…"));
        cancellationRequested();
    }

    // Called only on the GUI thread after the watcher is assigned.
    std::function<void()> cancellationRequested;

private:
    static void updateBar(QProgressBar *bar, qint64 bytes, qint64 size, bool preparing, bool complete)
    {
        constexpr int maximum = 1000;
        bar->setRange(0, preparing ? 0 : maximum);
        if (!preparing) {
            const int value = size > 0 ? int(double(qMin(bytes, size)) / double(size) * maximum) : 0;
            bar->setValue(complete ? maximum : value);
        }
    }

    double speed(qint64 bytes)
    {
        const qint64 now = clock_.elapsed();
        if (samples_.back().time == now)
            samples_.back().bytes = bytes;
        else
            samples_.push_back({now, bytes});
        const qint64 start = qMax<qint64>(0, now - 1000);
        while (samples_.size() > 1 && samples_[1].time <= start)
            samples_.pop_front();
        const auto &first = samples_.front();
        if (now == start)
            return 0;
        double baseline = double(first.bytes);
        if (first.time < start) {
            const auto &next = samples_[1];
            baseline += double(next.bytes - first.bytes) * double(start - first.time) / double(next.time - first.time);
        }
        return (double(bytes) - baseline) / double(now - start) / 1000.0;
    }

    struct Sample { qint64 time; qint64 bytes; };
    std::shared_ptr<TransferProgress> progress_;
    std::shared_ptr<OperationState> state_;
    QWidget *details_;
    QLabel *fileLabel_;
    QProgressBar *fileBar_;
    QLabel *filesLabel_;
    ByteCountLabel *bytesLabel_;
    QProgressBar *totalBar_;
    QLabel *speedLabel_;
    QPushButton *cancel_;
    QString countFormat_;
    QElapsedTimer clock_;
    std::deque<Sample> samples_;
};

template <typename Result, typename Work, typename Report>
void startMeasuredOperation(QWidget *owner, bool delayed, const QString &title, const QString &countFormat,
                            Work work, Report report, std::function<void()> finished,
                            std::shared_ptr<OperationState> state)
{
    if (!state)
        state = std::make_shared<OperationState>();
    auto progress = std::make_shared<TransferProgress>(bool(state->itemsCompleted));
    auto *dialog = new TransferDialog(owner, title, countFormat, progress, state);
    auto *watcher = startTask<Result>(owner, {}, [progress, state, work = std::move(work)](const auto &canceled) {
        return work(*progress, [&] {
            while (state->paused && !canceled())
                QThread::msleep(40);
            return canceled();
        });
    }, std::move(report), {}, [owner, dialog] {
        const bool wasActive = dialog->isActiveWindow();
        dialog->finish();
        if (wasActive)
            owner->activateWindow();
        dialog->deleteLater();
    });
    // Start the next queued job only after the result dialog has closed.
    QObject::connect(watcher, &QFutureWatcherBase::finished, owner, std::move(finished));
    state->cancel = [dialog] { dialog->reject(); };
    dialog->cancellationRequested = [watcher] { watcher->cancel(); };
    QObject::connect(owner, &QObject::destroyed, watcher, [watcher] { watcher->cancel(); });

    if (state->background)
        return;
    if (delayed) {
        QTimer::singleShot(1000, dialog, [dialog, watcher] {
            const auto showProgress = [dialog, watcher] {
                if (watcher->isRunning() && !watcher->isCanceled()) {
                    dialog->show();
                    dialog->refresh();
                }
            };
            auto *modal = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (modal && modal->parentWidget() == dialog->parentWidget()) {
                QObject::connect(modal, &QDialog::finished, dialog, showProgress, Qt::SingleShotConnection);
            } else {
                showProgress();
            }
        });
    } else {
        dialog->show();
        dialog->refresh();
    }
}

}

void startFileTransfer(QWidget *owner, const QList<QFileInfo> &items, const QString &source,
                       const QString &destination, const QString &targetName, TransferMode mode,
                       std::function<void(const FileTransferResult &)> report, std::function<void()> finished,
                       std::shared_ptr<OperationState> state, std::shared_ptr<const ZipSource> archive)
{
    const bool move = mode == TransferMode::Move;
    auto conflicts = std::make_shared<FileConflicts>(owner, move ? QStringLiteral("Move failed") : QStringLiteral("Copy failed"));
    startMeasuredOperation<FileTransferResult>(
        owner, true, move ? QStringLiteral("Moving items") : QStringLiteral("Copying items"),
        move ? QStringLiteral("Files moved: %1 / %2") : QStringLiteral("Files copied: %1 / %2"),
        [items, source, destination, targetName, mode, conflicts, archive](TransferProgress &progress, const CancellationCheck &canceled) {
            return runTransfer(items, source, destination, targetName, mode, progress, *conflicts, canceled, archive.get());
        }, std::move(report), std::move(finished), std::move(state));
}

void startFileRemoval(QWidget *owner, const QList<QFileInfo> &items, bool permanently,
                      std::function<void(const QStringList &)> report, std::function<void()> finished,
                            std::shared_ptr<OperationState> state)
{
    auto conflicts = std::make_shared<FileConflicts>(owner, QStringLiteral("Delete failed"));
    startMeasuredOperation<QStringList>(
        owner, isNetworkPath(items.constFirst().absoluteFilePath()),
        permanently ? QStringLiteral("Deleting items") : QStringLiteral("Moving items to the Recycle Bin"),
        permanently ? QStringLiteral("Files deleted: %1 / %2") : QStringLiteral("Files sent to trash: %1 / %2"),
        [items, permanently, conflicts](TransferProgress &progress, const CancellationCheck &canceled) {
            return runRemoval(items, permanently, progress, *conflicts, canceled);
        }, std::move(report), std::move(finished), std::move(state));
}
