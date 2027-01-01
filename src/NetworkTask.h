#pragma once

#include <QDateTime>
#include <QFutureWatcher>
#include <QHash>
#include <QPromise>
#include <QWidget>
#include <QtConcurrentRun>

#include <functional>
#include <optional>
#include <type_traits>
#include <utility>

class QProgressDialog;

bool isNetworkPath(const QString &path);
using CancellationCheck = std::function<bool()>;

bool isNetworkContainer(const QString &path);
void rememberNetworkServer(const QString &path);
QStringList networkChildren(const QString &path, const CancellationCheck &canceled, QString &error);

// Details that arrive with a share listing. Asking for them file by file is slow.
struct ItemDetails
{
    bool folder = false;
    bool file = false;
    bool executable = false;
    qint64 size = 0;
    qint64 allocated = 0;
    QDateTime modified;
    QString attributes;
};
using DetailsByPath = QHash<QString, ItemDetails>;

struct ShareFolder
{
    struct Entry
    {
        QString name;
        ItemDetails details;
    };
    QList<Entry> entries; // Entries read before an error are kept.
    QString error;
    bool accessible = true;
    bool disconnected = false; // The share went away. Opening it again can help.
};

// Linux shares mounted through GVfs answer one request for a whole folder much faster than one per file.
// Use FolderReader to walk folders on any file system.
bool listsInOneRequest(const QString &path);
ShareFolder readShareFolder(const QString &path, const CancellationCheck &canceled);

enum class RenameStatus { Renamed, CopyRequired, Failed };
struct RenameAttempt
{
    RenameStatus status;
    QString error;
};

#ifdef Q_OS_WIN
QString windowsLongPath(const QString &path);
bool isReadOnlyFile(const QString &path);
// Restore on failure or at movedTo after a successful source rename.
QString withReadOnlyCleared(const QString &path, const std::function<bool()> &retry, const QString &movedTo = {});
#endif

RenameAttempt tryDirectRename(const QString &source, const QString &destination, bool replace = false);
// These return an error or an empty string.
QString removeFile(const QString &path);
QString removeFolder(const QString &path); // Only an empty folder.
QString createFolder(const QString &path);
QString transferFile(const QString &source, const QString &destination,
                     const CancellationCheck &canceled, const std::function<void(qint64)> &progress);
QProgressDialog *createOperationProgress(QWidget *owner, const QString &title, const QString &message);
void showNetworkProgress(QWidget *owner, QFutureWatcherBase *watcher, const QString &message,
                         const std::function<void()> &onCancel = {});

template <typename Result, typename Work, typename Done>
QFutureWatcher<Result> *startTask(QWidget *owner, const QString &progressMessage, Work work, Done done,
                                  std::function<void()> onCancel = {}, std::function<void()> onFinished = {})
{
    auto *watcher = new QFutureWatcher<Result>(owner);
    if (!progressMessage.isEmpty())
        showNetworkProgress(owner, watcher, progressMessage, onCancel);
    QObject::connect(watcher, &QFutureWatcher<Result>::finished, owner,
                     [watcher, done = std::move(done), onFinished = std::move(onFinished)] {
        if (onFinished)
            onFinished();
        if (!watcher->isCanceled() && watcher->future().resultCount() != 0)
            done(watcher->result());
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run([work = std::move(work)](QPromise<Result> &promise) {
        if (promise.isCanceled())
            return;
        Result result = work([&promise] { return promise.isCanceled(); });
        if (!promise.isCanceled())
            promise.addResult(std::move(result));
    }));
    return watcher;
}

template <typename Work, typename Done>
void runFileTask(QWidget *owner, bool network, const QString &message, Work work, Done done,
                 std::function<void()> refresh = {})
{
    if (network) {
        startTask<std::invoke_result_t<Work, CancellationCheck>>(owner, message, std::move(work), std::move(done),
                                                                 {}, std::move(refresh));
    } else {
        done(work(CancellationCheck([] { return false; })));
    }
}
