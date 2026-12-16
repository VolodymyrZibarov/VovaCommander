#include "FileTransfer.h"

#include "FileConflicts.h"
#include "FileSize.h"
#include "NetworkTask.h"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFontMetrics>
#include <QHash>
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
    QString destinationName;
    QList<Entry> entries;
    bool directory = false;
};

struct MovePreparation
{
    FileTransferResult result;
    QList<QFileInfo> copyItems;
    QHash<QString, FileTarget> targets;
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
    bool fileBusy = false;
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

struct TransferContext
{
    TransferProgress &progress;
    FileConflicts &conflicts;
    const CancellationCheck &canceled;
    bool batch = false;
};

class TransferDialog final : public QDialog
{
public:
    TransferDialog(QWidget *owner, const QString &title, const QString &countFormat,
                   std::shared_ptr<TransferProgress> progress)
        : QDialog(owner), progress_(std::move(progress)),
          fileLabel_(new QLabel(this)), fileBar_(new QProgressBar(this)),
          filesLabel_(new QLabel(this)), bytesLabel_(new QLabel(this)), totalBar_(new QProgressBar(this)),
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
    QString countFormat_;
    QElapsedTimer clock_;
    std::deque<Sample> samples_;
};

bool isRegularDirectory(const QFileInfo &item)
{
    return item.isDir() && !item.isSymLink() && !item.isJunction();
}

RenameAttempt placeByRename(const QString &source, const FileTarget &target)
{
    QString backup;
    if (target.action == FileConflictAction::RenameExisting && hasFileSystemEntry(target.path)) {
        if (QFileInfo(target.path).isDir())
            return {RenameStatus::Failed, QStringLiteral("The destination name belongs to a folder.")};
        backup = availableFileName(target.path);
        const RenameAttempt rename = tryDirectRename(target.path, backup);
        if (rename.status != RenameStatus::Renamed)
            return {RenameStatus::Failed, QStringLiteral("Cannot rename the existing destination file. %1").arg(rename.error)};
    }
    const RenameAttempt rename = tryDirectRename(source, target.path, target.action == FileConflictAction::Overwrite);
    if (rename.status != RenameStatus::Renamed && !backup.isEmpty()) {
        if (tryDirectRename(backup, target.path).status != RenameStatus::Renamed)
            return {RenameStatus::Failed, QStringLiteral("The original destination is preserved as “%1”.").arg(backup)};
    }
    return rename;
}

QString resolveDestination(const QString &source, const QString &destination, bool allowSource = false)
{
    const QString target = QFileInfo(destination).canonicalFilePath();
    if (target.isEmpty() || !QDir(target).exists()
        || (!allowSource && target == QFileInfo(source).canonicalFilePath())) {
        return {};
    }
    return target;
}

MovePreparation moveByRename(const QList<QFileInfo> &items, const QString &source, const QString &destination,
                             FileConflicts &conflicts, const CancellationCheck &canceled)
{
    MovePreparation preparation;
    const QString target = resolveDestination(source, destination);
    preparation.result.validDestination = !target.isEmpty();
    if (!preparation.result.validDestination)
        return preparation;

    const QDir directory(target);
    for (QFileInfo item : items) {
        if (canceled() || conflicts.aborted())
            break;
        item.refresh();
        const QString name = item.fileName();
        const QString destinationPath = directory.filePath(name);
        QString error;
        if (!item.isFile() || item.isSymLink() || item.isJunction()) {
            error = QStringLiteral("Select a regular file to move.");
        } else {
            const FileTarget chosen = conflicts.resolve(item.absoluteFilePath(), destinationPath, items.size() > 1, canceled);
            if (chosen.action == FileConflictAction::Abort)
                break;
            if (chosen.action == FileConflictAction::Skip) {
                error = chosen.error;
            } else {
                const RenameAttempt attempt = placeByRename(item.absoluteFilePath(), chosen);
                if (attempt.status == RenameStatus::CopyRequired) {
                    preparation.copyItems.append(item);
                    preparation.targets.insert(item.absoluteFilePath(), chosen);
                } else if (attempt.status == RenameStatus::Failed) {
                    error = attempt.error;
                }
            }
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

QString collectItem(QFileInfo item, const QDir &destination, const QString &targetName, bool move, TransferItem &plan,
                    const CancellationCheck &canceled)
{
    item.refresh();
    plan.name = item.fileName();
    plan.destinationName = targetName.isEmpty() ? plan.name : targetName;
    if (item.isSymLink() || item.isJunction() || (!item.isFile() && (move || !item.isDir()))) {
        return move ? QStringLiteral("Select a regular file to move.")
                    : QStringLiteral("Select a regular file or folder to copy.");
    }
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

QString copyToTarget(const QString &source, const FileTarget &target, bool move, const CancellationCheck &canceled,
                     const std::function<void(qint64)> &progress)
{
    if (target.action != FileConflictAction::Overwrite && target.action != FileConflictAction::RenameExisting)
        return transferFile(source, target.path, move, canceled, progress);

    QTemporaryDir stage(QFileInfo(target.path).absoluteDir().filePath(QStringLiteral(".vovacommander-copy-XXXXXX")));
    if (!stage.isValid())
        return QStringLiteral("Cannot create a temporary folder in the destination.");
    const QString stagedFile = stage.filePath(QStringLiteral("contents"));
    const QString error = transferFile(source, stagedFile, false, canceled, progress);
    if (!error.isEmpty() || canceled())
        return error;
    const RenameAttempt published = placeByRename(stagedFile, target);
    if (published.status != RenameStatus::Renamed)
        return QStringLiteral("Cannot place the copied file in the destination. %1").arg(published.error);
    if (move && !QFile::remove(source))
        return QStringLiteral("The file was copied, but its source could not be removed.");
    return {};
}

QString transferEntry(const Entry &entry, const QString &source, const QString &destination, bool move,
                      TransferContext &context, const FileTarget *preparedTarget = nullptr)
{
    const QFileInfo item(source);
    if (!item.isFile() || item.isSymLink() || item.isJunction() || item.size() != entry.size)
        return QStringLiteral("The file changed after the transfer was planned.");

    const FileTarget target = preparedTarget ? *preparedTarget
        : context.conflicts.resolve(source, destination, context.batch, context.canceled);
    if (!target.error.isEmpty() || target.action == FileConflictAction::Abort)
        return target.error;
    if (target.action == FileConflictAction::Skip) {
        context.progress.update([&](Progress &state) {
            --state.totalFiles;
            state.totalBytes -= entry.size;
        });
        return {};
    }

    qint64 lastReported = 0;
    context.progress.update([&](Progress &state) {
        state.fileName = QDir::toNativeSeparators(entry.relativePath);
        state.fileSize = entry.size;
        state.fileBytes = 0;
        state.fileFinished = false;
    });
    const QString error = copyToTarget(source, target, move, context.canceled, [&](qint64 bytes) {
        context.progress.update([&](Progress &state) {
            state.fileBytes = qBound<qint64>(0, bytes, entry.size);
            state.transferredBytes += qMax<qint64>(0, bytes - lastReported);
            lastReported = qMax(lastReported, bytes);
        });
    });
    context.progress.update([&](Progress &state) {
        if (error.isEmpty() && !context.canceled()) {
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

QString transferItem(const TransferItem &item, const QDir &destination, bool move,
                     TransferContext &context, const FileTarget *preparedTarget)
{
    const QString target = destination.filePath(item.destinationName);
    if (!item.directory)
        return transferEntry(item.entries.constFirst(), item.source, target, move, context, preparedTarget);

    const QFileInfo root(item.source);
    if (!isRegularDirectory(root))
        return QStringLiteral("The source folder changed after the transfer was planned.");

    const bool merge = isRegularDirectory(QFileInfo(target));
    if (merge && isWithinFolder(root, QFileInfo(target), context.canceled))
        return QStringLiteral("A folder cannot be copied into itself.");
    if (!merge && hasFileSystemEntry(target))
        return QStringLiteral("The destination name is already in use by a file or link.");
    std::unique_ptr<QTemporaryDir> staging;
    QDir output(target);
    if (!merge) {
        // Keep incomplete new folders out of the destination's final path.
        staging = std::make_unique<QTemporaryDir>(destination.filePath(QStringLiteral(".vovacommander-copy-XXXXXX")));
        if (!staging->isValid() || !QDir(staging->path()).mkdir(QStringLiteral("contents")))
            return QStringLiteral("Cannot create a temporary folder in the destination.");
        output = QDir(staging->filePath(QStringLiteral("contents")));
    }

    const QDir source(item.source);
    const Progress before = context.progress.snapshot();
    const QDir outputRoot(output.canonicalPath());
    QString error;
    for (const Entry &entry : item.entries) {
        if (context.canceled())
            break;
        const QString outputPath = output.filePath(entry.relativePath);
        const QString parentPath = QFileInfo(outputPath).absoluteDir().canonicalPath();
        const QString relativeParent = outputRoot.relativeFilePath(parentPath);
        if (parentPath.isEmpty() || relativeParent == QStringLiteral("..")
            || relativeParent.startsWith(QStringLiteral("../")) || QDir::isAbsolutePath(relativeParent)) {
            error = QStringLiteral("The destination folder changed during the copy.");
            break;
        }
        if (entry.directory) {
            const QFileInfo folder(source.filePath(entry.relativePath));
            if (!isRegularDirectory(folder))
                error = QStringLiteral("Folder “%1” changed after the transfer was planned.").arg(entry.relativePath);
            else if (!isRegularDirectory(QFileInfo(outputPath)) && !output.mkdir(entry.relativePath))
                error = QStringLiteral("Cannot create a copy of folder “%1”.").arg(entry.relativePath);
        } else {
            error = transferEntry(entry, source.filePath(entry.relativePath), outputPath, false, context);
            if (!error.isEmpty())
                error = QStringLiteral("%1 — %2").arg(entry.relativePath, error);
        }
        if (!error.isEmpty())
            break;
    }
    if (staging) {
        if (error.isEmpty() && !context.canceled()
            && tryDirectRename(output.absolutePath(), target).status != RenameStatus::Renamed) {
            error = QStringLiteral("Cannot place the copied folder in the destination.");
        }
        if (!error.isEmpty() || context.canceled()) {
            context.progress.update([&](Progress &state) {
                state.completedBytes = before.completedBytes;
                state.completedFiles = before.completedFiles;
            });
        }
    }
    return error;
}

FileTransferResult runTransfer(const QList<QFileInfo> &items, const QString &source, const QString &destination,
                               const QString &targetName, bool move, const QHash<QString, FileTarget> &preparedTargets,
                               TransferProgress &progress, FileConflicts &conflicts, const CancellationCheck &canceled)
{
    FileTransferResult result;
    const QString targetPath = resolveDestination(source, destination, !move && !targetName.isEmpty());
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
        const QString error = collectItem(item, target, targetName, move, plan, canceled);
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
    const CancellationCheck stop = [&] { return canceled() || conflicts.aborted(); };
    TransferContext context{progress, conflicts, stop, totalFiles > 1};
    for (const TransferItem &plan : std::as_const(plans)) {
        if (stop())
            break;
        const auto prepared = preparedTargets.constFind(plan.source);
        const QString error = transferItem(plan, target, move, context, prepared == preparedTargets.cend() ? nullptr : &prepared.value());
        if (!error.isEmpty())
            result.failures.append(QStringLiteral("%1 — %2").arg(plan.name, error));
    }
    return result;
}

struct RemovalEntry
{
    QString path;
    QList<RemovalEntry> children;
    qint64 files = 0;
    qint64 bytes = 0;
    bool directory = false;
    bool link = false;
};

QString collectRemoval(const QFileInfo &item, RemovalEntry &entry, const CancellationCheck &canceled)
{
    entry.path = item.absoluteFilePath();
    entry.link = item.isSymLink() || item.isJunction();
    if (!entry.link && !item.exists())
        return QStringLiteral("“%1” is no longer available.").arg(item.fileName());
    entry.directory = !entry.link && item.isDir();
    if (!entry.directory) {
        entry.files = 1;
        entry.bytes = !entry.link && item.isFile() ? item.size() : 0;
        return {};
    }

    std::error_code error;
    std::filesystem::directory_iterator child(item.filesystemAbsoluteFilePath(), error);
    const std::filesystem::directory_iterator end;
    for (; !error && child != end && !canceled(); child.increment(error)) {
        RemovalEntry next;
        const QString failure = collectRemoval(QFileInfo(child->path()), next, canceled);
        if (!failure.isEmpty())
            return failure;
        entry.files += next.files;
        entry.bytes += next.bytes;
        entry.children.append(std::move(next));
    }
    if (error)
        return QStringLiteral("Cannot read folder “%1” — %2").arg(item.filePath(), QString::fromLocal8Bit(error.message()));
    return {};
}

QString removeEntry(const RemovalEntry &entry, const QString &parent, bool permanently,
                    TransferProgress &progress, const CancellationCheck &canceled)
{
    if (canceled())
        return {};
    const QFileInfo item(entry.path);
    const bool isLink = item.isSymLink() || item.isJunction();
    if (isLink != entry.link || (!isLink && (!item.exists() || item.isDir() != entry.directory))
        || QFileInfo(item.absolutePath()).canonicalFilePath() != parent) {
        return QStringLiteral("“%1” changed after the removal was planned.").arg(item.fileName());
    }
    if (permanently && entry.directory) {
        const QString folder = item.canonicalFilePath();
        if (folder.isEmpty())
            return QStringLiteral("Cannot open “%1”.").arg(item.fileName());
        for (const RemovalEntry &child : entry.children) {
            if (canceled())
                return {};
            const QString error = removeEntry(child, folder, true, progress, canceled);
            if (!error.isEmpty())
                return error;
        }
    }
    if (canceled())
        return {};

    const qint64 files = permanently && entry.directory ? 0 : entry.files;
    const qint64 bytes = permanently && entry.directory ? 0 : entry.bytes;
    progress.update([&](Progress &state) {
        state.fileName = QDir::toNativeSeparators(entry.path);
        state.fileSize = bytes;
        state.fileBytes = 0;
        state.fileFinished = false;
        state.fileBusy = true;
    });
    QFile file(entry.path);
    bool removed;
    if (permanently) {
        bool removeDirectory = entry.directory;
#ifdef Q_OS_WIN
        removeDirectory |= item.isJunction() || (item.isSymbolicLink() && item.isDir());
#endif
        removed = removeDirectory ? QDir().rmdir(entry.path) : file.remove();
    } else {
        removed = file.moveToTrash();
    }
    progress.update([&](Progress &state) {
        state.fileBusy = false;
        state.fileFinished = removed;
        if (removed) {
            state.completedFiles += files;
            state.completedBytes += bytes;
            state.transferredBytes += bytes;
            state.fileBytes = bytes;
        }
    });
    if (!removed) {
        return permanently ? QStringLiteral("Cannot delete “%1”.").arg(item.filePath())
                           : QStringLiteral("%1 — %2").arg(item.fileName(), file.errorString());
    }
    return {};
}

QStringList runRemoval(const QList<QFileInfo> &items, bool permanently, TransferProgress &progress,
                       const CancellationCheck &canceled)
{
    QStringList failures;
    QList<RemovalEntry> plans;
    qint64 totalFiles = 0;
    qint64 totalBytes = 0;
    const QString parent = QFileInfo(items.constFirst().absolutePath()).canonicalFilePath();
    for (QFileInfo item : items) {
        if (canceled())
            return failures;
        item.refresh();
        RemovalEntry entry;
        const QString error = collectRemoval(item, entry, canceled);
        if (!error.isEmpty()) {
            failures.append(error);
            continue;
        }
        totalFiles += entry.files;
        totalBytes += entry.bytes;
        plans.append(std::move(entry));
    }
    progress.update([&](Progress &state) {
        state.totalFiles = totalFiles;
        state.totalBytes = totalBytes;
        state.preparing = false;
    });
    for (const RemovalEntry &entry : std::as_const(plans)) {
        if (canceled())
            break;
        const QString error = removeEntry(entry, parent, permanently, progress, canceled);
        if (!error.isEmpty())
            failures.append(error);
    }
    return failures;
}

template <typename Result, typename Work, typename Report>
void startMeasuredOperation(QWidget *owner, bool network, const QString &title, const QString &countFormat,
                            Work work, Report report, std::function<void()> finished)
{
    auto progress = std::make_shared<TransferProgress>();
    auto *dialog = new TransferDialog(owner, title, countFormat, progress);
    auto *watcher = startTask<Result>(owner, {}, [progress, work = std::move(work)](const auto &canceled) {
        return work(*progress, canceled);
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

    if (network) {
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

void startCopyTransfer(QWidget *owner, const QList<QFileInfo> &items, const QString &source,
                       const QString &destination, const QString &targetName, bool move,
                       std::shared_ptr<FileConflicts> conflicts, const QHash<QString, FileTarget> &preparedTargets,
                       std::function<void(const FileTransferResult &)> report, std::function<void()> finished)
{
    startMeasuredOperation<FileTransferResult>(
        owner, isNetworkPath(source) || isNetworkPath(destination),
        move ? QStringLiteral("Moving files") : QStringLiteral("Copying items"),
        move ? QStringLiteral("Files moved: %1 / %2") : QStringLiteral("Files copied: %1 / %2"),
        [items, source, destination, targetName, move, conflicts, preparedTargets](TransferProgress &progress,
                                                                                 const CancellationCheck &canceled) {
            return runTransfer(items, source, destination, targetName, move, preparedTargets, progress, *conflicts, canceled);
        }, std::move(report), std::move(finished));
}

}

void startFileTransfer(QWidget *owner, const QList<QFileInfo> &items, const QString &source,
                       const QString &destination, const QString &targetName, bool move,
                       std::function<void(const FileTransferResult &)> report, std::function<void()> finished)
{
    auto conflicts = std::make_shared<FileConflicts>(owner);
    if (!move) {
        startCopyTransfer(owner, items, source, destination, targetName, false, conflicts, {},
                          std::move(report), std::move(finished));
        return;
    }

    auto *watcher = startTask<MovePreparation>(owner, {}, [items, source, destination, conflicts](const auto &canceled) {
        return moveByRename(items, source, destination, *conflicts, canceled);
    }, [owner, source, destination, conflicts, report = std::move(report),
        finished = std::move(finished)](const MovePreparation &preparation) {
        if (preparation.copyItems.isEmpty() || conflicts->aborted()) {
            finished();
            report(preparation.result);
            return;
        }
        startCopyTransfer(owner, preparation.copyItems, source, destination, {}, true, conflicts, preparation.targets,
                          [report, failures = preparation.result.failures](const FileTransferResult &result) {
            report({result.validDestination, failures + result.failures});
        }, finished);
    });
    QObject::connect(owner, &QObject::destroyed, watcher, [watcher] { watcher->cancel(); });
}

void startFileRemoval(QWidget *owner, const QList<QFileInfo> &items, bool permanently,
                      std::function<void(const QStringList &)> report, std::function<void()> finished)
{
    startMeasuredOperation<QStringList>(
        owner, isNetworkPath(items.constFirst().absoluteFilePath()),
        permanently ? QStringLiteral("Deleting items") : QStringLiteral("Moving items to the Recycle Bin"),
        permanently ? QStringLiteral("Files deleted: %1 / %2") : QStringLiteral("Files sent to trash: %1 / %2"),
        [items, permanently](TransferProgress &progress, const CancellationCheck &canceled) {
            return runRemoval(items, permanently, progress, canceled);
        }, std::move(report), std::move(finished));
}
