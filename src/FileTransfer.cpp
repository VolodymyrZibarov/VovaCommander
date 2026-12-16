#include "FileTransfer.h"

#include "FileSize.h"
#include "NetworkTask.h"

#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFontMetrics>
#include <QLabel>
#include <QMutex>
#include <QProgressBar>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QVBoxLayout>

#include <deque>
#include <filesystem>
#include <memory>

namespace {

struct Entry
{
    QString relativePath;
    qint64 size = 0;
    bool directory = false;
};

struct TransferItem
{
    QString name;
    QString source;
    QList<Entry> entries;
    bool directory = false;
};

struct MovePreparation
{
    FileTransferResult result;
    QList<QFileInfo> copyItems;
};

struct Progress
{
    QString fileName;
    qint64 fileSize = 0;
    qint64 fileBytes = 0;
    qint64 completedFiles = 0;
    qint64 totalFiles = 0;
    qint64 completedBytes = 0;
    qint64 totalBytes = 0;
    qint64 transferredBytes = 0;
    bool preparing = true;
    bool fileFinished = false;
};

class TransferProgress
{
public:
    Progress snapshot()
    {
        const QMutexLocker lock(&mutex_);
        return progress_;
    }

    template <typename Change>
    void update(const Change &change)
    {
        const QMutexLocker lock(&mutex_);
        change(progress_);
    }

private:
    QMutex mutex_;
    Progress progress_;
};

class TransferDialog final : public QDialog
{
public:
    TransferDialog(QWidget *owner, bool move, std::shared_ptr<TransferProgress> progress)
        : QDialog(owner), progress_(std::move(progress)),
          fileLabel_(new QLabel(this)), fileBar_(new QProgressBar(this)),
          filesLabel_(new QLabel(this)), bytesLabel_(new QLabel(this)), totalBar_(new QProgressBar(this)),
          speedLabel_(new QLabel(this)), cancel_(new QPushButton(QStringLiteral("Cancel"), this)),
          moved_(move)
    {
        setWindowTitle(move ? QStringLiteral("Moving files") : QStringLiteral("Copying items"));
        setWindowModality(Qt::WindowModal);

        fileLabel_->setTextFormat(Qt::PlainText);
        fileLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        fileBar_->setAccessibleName(QStringLiteral("Current file progress"));
        totalBar_->setAccessibleName(QStringLiteral("Overall transfer progress"));
        auto *layout = new QVBoxLayout(this);
        layout->addWidget(fileLabel_);
        layout->addWidget(fileBar_);
        layout->addSpacing(8);
        layout->addWidget(filesLabel_);
        layout->addWidget(bytesLabel_);
        layout->addWidget(totalBar_);
        layout->addWidget(speedLabel_);
        layout->addWidget(cancel_, 0, Qt::AlignRight);
        connect(cancel_, &QPushButton::clicked, this, &QDialog::reject);
        resize(500, sizeHint().height());

        clock_.start();
        samples_.push_back({0, 0});
        refresh();
        auto *timer = new QTimer(this);
        connect(timer, &QTimer::timeout, this, [this] { refresh(); });
        timer->start(100);
    }

    void refresh()
    {
        const Progress progress = progress_->snapshot();
        if (!cancel_->isEnabled())
            return;
        const qint64 total = progress.completedBytes + (progress.fileFinished ? 0 : progress.fileBytes);
        updateBar(fileBar_, progress.fileBytes, progress.fileSize, progress.preparing, progress.fileFinished);
        updateBar(totalBar_, total, progress.totalBytes, progress.preparing,
                  progress.totalFiles > 0 && progress.totalFiles == progress.completedFiles);

        const QString fileName = progress.preparing ? QStringLiteral("Collecting files…") : progress.fileName;
        fileLabel_->setText(fileLabel_->fontMetrics().elidedText(fileName, Qt::ElideMiddle, fileLabel_->width()));
        if (fileLabel_->toolTip() != fileName)
            fileLabel_->setToolTip(fileName);
        filesLabel_->setText((moved_ ? QStringLiteral("Files moved: %1 / %2") : QStringLiteral("Files copied: %1 / %2"))
                                 .arg(formatByteCount(progress.completedFiles), formatByteCount(progress.totalFiles)));
        bytesLabel_->setText(QStringLiteral("Total size: %1 / %2 bytes")
                                 .arg(formatByteCount(total), formatByteCount(progress.totalBytes)));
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
    QLabel *fileLabel_;
    QProgressBar *fileBar_;
    QLabel *filesLabel_;
    QLabel *bytesLabel_;
    QProgressBar *totalBar_;
    QLabel *speedLabel_;
    QPushButton *cancel_;
    bool moved_;
    QElapsedTimer clock_;
    std::deque<Sample> samples_;
};

bool destinationExists(const QString &path)
{
    const QFileInfo item(path);
    return item.exists() || item.isSymLink() || item.isJunction();
}

QString resolveDestination(const QString &source, const QString &destination)
{
    const QString target = QFileInfo(destination).canonicalFilePath();
    if (target.isEmpty() || !QDir(target).exists() || target == QFileInfo(source).canonicalFilePath())
        return {};
    return target;
}

MovePreparation moveByRename(const QList<QFileInfo> &items, const QString &source, const QString &destination,
                             const CancellationCheck &canceled)
{
    MovePreparation preparation;
    const QString target = resolveDestination(source, destination);
    preparation.result.validDestination = !target.isEmpty();
    if (!preparation.result.validDestination)
        return preparation;

    const QDir directory(target);
    for (QFileInfo item : items) {
        if (canceled())
            break;
        item.refresh();
        const QString name = item.fileName();
        const QString destinationPath = directory.filePath(name);
        QString error;
        if (!item.isFile() || item.isSymLink() || item.isJunction()) {
            error = QStringLiteral("Select a regular file to move.");
        } else if (destinationExists(destinationPath)) {
            error = QStringLiteral("The destination already contains this name.");
        } else {
            const RenameAttempt attempt = tryDirectRename(item.absoluteFilePath(), destinationPath);
            if (attempt.status == RenameStatus::CopyRequired)
                preparation.copyItems.append(item);
            else if (attempt.status == RenameStatus::Failed)
                error = attempt.error;
        }
        if (!error.isEmpty())
            preparation.result.failures.append(QStringLiteral("%1 — %2").arg(name, error));
    }
    return preparation;
}

bool isWithinFolder(const QFileInfo &source, const QFileInfo &destination, const CancellationCheck &canceled)
{
    const auto folder = source.filesystemAbsoluteFilePath();
    for (auto parent = destination.filesystemAbsoluteFilePath(); !parent.empty() && !canceled();) {
        std::error_code error;
        if (folder == parent || std::filesystem::equivalent(folder, parent, error))
            return true;
        const auto next = parent.parent_path();
        if (next == parent)
            break;
        parent = next;
    }
    return false;
}

QString collectFolder(const QDir &root, const QFileInfo &folder, QList<Entry> &entries,
                      const CancellationCheck &canceled)
{
    if (canceled())
        return {};
    std::error_code error;
    std::filesystem::directory_iterator entry(folder.filesystemAbsoluteFilePath(), error);
    const std::filesystem::directory_iterator end;
    for (; !error && entry != end && !canceled(); entry.increment(error)) {
        const QFileInfo item(entry->path());
        const QString relativePath = root.relativeFilePath(item.absoluteFilePath());
        if (item.isSymLink() || item.isJunction())
            return QStringLiteral("Cannot copy linked item “%1”.").arg(item.filePath());
        if (item.isDir()) {
            entries.append({relativePath, 0, true});
            const QString failure = collectFolder(root, item, entries, canceled);
            if (!failure.isEmpty())
                return failure;
        } else if (item.isFile()) {
            entries.append({relativePath, item.size(), false});
        } else {
            return QStringLiteral("Cannot copy unsupported item “%1”.").arg(item.filePath());
        }
    }
    if (error)
        return QStringLiteral("Cannot read folder “%1” — %2").arg(folder.filePath(), QString::fromLocal8Bit(error.message()));
    return {};
}

QString collectItem(QFileInfo item, const QDir &destination, bool move, TransferItem &plan,
                    const CancellationCheck &canceled)
{
    item.refresh();
    plan.name = item.fileName();
    if (item.isSymLink() || item.isJunction() || (!item.isFile() && (move || !item.isDir()))) {
        return move ? QStringLiteral("Select a regular file to move.")
                    : QStringLiteral("Select a regular file or folder to copy.");
    }
    if (destinationExists(destination.filePath(plan.name)))
        return QStringLiteral("The destination already contains this name.");
    plan.directory = item.isDir();
    plan.source = item.absoluteFilePath();
    if (!plan.directory) {
        plan.entries.append({plan.name, item.size(), false});
        return {};
    }
    plan.source = item.canonicalFilePath();
    if (plan.source.isEmpty())
        return QStringLiteral("The source folder is no longer available.");
    const QFileInfo root(plan.source);
    if (isWithinFolder(root, QFileInfo(destination.absolutePath()), canceled))
        return QStringLiteral("A folder cannot be copied into itself.");
    return collectFolder(QDir(plan.source), root, plan.entries, canceled);
}

QString transferEntry(const Entry &entry, const QString &source, const QString &target, bool move,
                      TransferProgress &progress, const CancellationCheck &canceled)
{
    const QFileInfo item(source);
    if (!item.isFile() || item.isSymLink() || item.isJunction() || item.size() != entry.size)
        return QStringLiteral("The file changed after the transfer was planned.");

    qint64 lastReported = 0;
    progress.update([&](Progress &state) {
        state.fileName = QDir::toNativeSeparators(entry.relativePath);
        state.fileSize = entry.size;
        state.fileBytes = 0;
        state.fileFinished = false;
    });
    const QString error = transferFile(source, target, move, canceled, [&](qint64 bytes) {
        progress.update([&](Progress &state) {
            state.fileBytes = qBound<qint64>(0, bytes, entry.size);
            state.transferredBytes += qMax<qint64>(0, bytes - lastReported);
            lastReported = qMax(lastReported, bytes);
        });
    });
    progress.update([&](Progress &state) {
        if (error.isEmpty() && !canceled()) {
            ++state.completedFiles;
            state.completedBytes += entry.size;
            state.fileBytes = entry.size;
            state.fileFinished = true;
        } else {
            state.fileBytes = 0;
        }
    });
    return error;
}

QString transferItem(const TransferItem &item, QDir destination, bool move,
                     TransferProgress &progress, const CancellationCheck &canceled)
{
    const QString target = destination.filePath(item.name);
    if (destinationExists(target))
        return QStringLiteral("The destination already contains this name.");
    if (!item.directory)
        return transferEntry(item.entries.constFirst(), item.source, target, move, progress, canceled);

    const QFileInfo root(item.source);
    if (!root.isDir() || root.isSymLink() || root.isJunction())
        return QStringLiteral("The source folder changed after the transfer was planned.");

    // Keep incomplete folder copies out of the destination's final path.
    QTemporaryDir staging(destination.filePath(QStringLiteral(".vovacommander-copy-XXXXXX")));
    if (!staging.isValid() || !QDir(staging.path()).mkdir(QStringLiteral("contents")))
        return QStringLiteral("Cannot create a temporary folder in the destination.");
    const QDir staged(staging.filePath(QStringLiteral("contents")));
    const QDir source(item.source);
    const Progress before = progress.snapshot();
    QString error;
    for (const Entry &entry : item.entries) {
        if (canceled())
            break;
        if (entry.directory) {
            const QFileInfo folder(source.filePath(entry.relativePath));
            if (!folder.isDir() || folder.isSymLink() || folder.isJunction())
                error = QStringLiteral("Folder “%1” changed after the transfer was planned.").arg(entry.relativePath);
            else if (!staged.mkdir(entry.relativePath))
                error = QStringLiteral("Cannot create a copy of folder “%1”.").arg(entry.relativePath);
        } else {
            error = transferEntry(entry, source.filePath(entry.relativePath), staged.filePath(entry.relativePath),
                                  false, progress, canceled);
            if (!error.isEmpty())
                error = QStringLiteral("%1 — %2").arg(entry.relativePath, error);
        }
        if (!error.isEmpty())
            break;
    }
    if (error.isEmpty() && !canceled() && !destination.rename(staged.absolutePath(), item.name))
        error = QStringLiteral("Cannot place the copied folder in the destination.");
    if (!error.isEmpty() || canceled()) {
        progress.update([&](Progress &state) {
            state.completedBytes = before.completedBytes;
            state.completedFiles = before.completedFiles;
        });
    }
    return error;
}

FileTransferResult runTransfer(const QList<QFileInfo> &items, const QString &source, const QString &destination,
                               bool move, TransferProgress &progress, const CancellationCheck &canceled)
{
    FileTransferResult result;
    const QString targetPath = resolveDestination(source, destination);
    result.validDestination = !targetPath.isEmpty();
    if (!result.validDestination)
        return result;
    const QDir target(targetPath);
    QList<TransferItem> plans;
    qint64 totalFiles = 0;
    qint64 totalBytes = 0;
    for (const QFileInfo &item : items) {
        if (canceled())
            return result;
        TransferItem plan;
        const QString error = collectItem(item, target, move, plan, canceled);
        if (!error.isEmpty()) {
            result.failures.append(QStringLiteral("%1 — %2").arg(plan.name, error));
            continue;
        }
        for (const Entry &entry : std::as_const(plan.entries)) {
            if (!entry.directory) {
                ++totalFiles;
                totalBytes += entry.size;
            }
        }
        plans.append(std::move(plan));
    }
    progress.update([&](Progress &state) {
        state.totalFiles = totalFiles;
        state.totalBytes = totalBytes;
        state.preparing = false;
    });
    for (const TransferItem &plan : std::as_const(plans)) {
        if (canceled())
            break;
        const QString error = transferItem(plan, target, move, progress, canceled);
        if (!error.isEmpty())
            result.failures.append(QStringLiteral("%1 — %2").arg(plan.name, error));
    }
    return result;
}

void startCopyTransfer(QWidget *owner, const QList<QFileInfo> &items, const QString &source,
                       const QString &destination, bool move,
                       std::function<void(const FileTransferResult &)> report, std::function<void()> finished)
{
    auto progress = std::make_shared<TransferProgress>();
    auto *dialog = new TransferDialog(owner, move, progress);
    auto *watcher = startTask<FileTransferResult>(owner, {}, [=](const auto &canceled) {
        return runTransfer(items, source, destination, move, *progress, canceled);
    }, std::move(report), {}, [owner, dialog, finished = std::move(finished)] {
        const bool wasActive = dialog->isActiveWindow();
        dialog->done(QDialog::Accepted);
        if (wasActive)
            owner->activateWindow();
        dialog->deleteLater();
        finished();
    });
    dialog->cancellationRequested = [watcher] { watcher->cancel(); };
    QObject::connect(owner, &QObject::destroyed, watcher, [watcher] { watcher->cancel(); });

    if (isNetworkPath(source) || isNetworkPath(destination)) {
        QTimer::singleShot(1000, dialog, [dialog, watcher] {
            if (watcher->isRunning() && !watcher->isCanceled()) {
                dialog->show();
                dialog->refresh();
            }
        });
    } else {
        dialog->show();
        dialog->refresh();
    }
}

}

void startFileTransfer(QWidget *owner, const QList<QFileInfo> &items, const QString &source,
                       const QString &destination, bool move,
                       std::function<void(const FileTransferResult &)> report, std::function<void()> finished)
{
    if (!move) {
        startCopyTransfer(owner, items, source, destination, false, std::move(report), std::move(finished));
        return;
    }

    auto *watcher = startTask<MovePreparation>(owner, {}, [items, source, destination](const auto &canceled) {
        return moveByRename(items, source, destination, canceled);
    }, [owner, source, destination, report = std::move(report), finished = std::move(finished)](const MovePreparation &preparation) {
        if (preparation.copyItems.isEmpty()) {
            finished();
            report(preparation.result);
            return;
        }
        startCopyTransfer(owner, preparation.copyItems, source, destination, true,
                          [report, failures = preparation.result.failures](const FileTransferResult &result) {
            report({result.validDestination, failures + result.failures});
        }, finished);
    });
    QObject::connect(owner, &QObject::destroyed, watcher, [watcher] { watcher->cancel(); });
}
