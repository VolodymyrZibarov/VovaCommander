#include "NetworkTask.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProgressDialog>
#include <QTimer>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <system_error>
#endif

bool isNetworkPath(const QString &path)
{
#ifdef Q_OS_WIN
    QString normalized = QDir::fromNativeSeparators(path);
    if (normalized.startsWith(QStringLiteral("//?/UNC/"), Qt::CaseInsensitive))
        return true;
    if (normalized.startsWith(QStringLiteral("//?/")))
        normalized.remove(0, 4);
    if (normalized.startsWith(QStringLiteral("//")))
        return true;
    if (normalized.size() >= 3 && normalized.at(1) == u':' && normalized.at(2) == u'/') {
        const QString root = QDir::toNativeSeparators(normalized.left(3));
        return GetDriveTypeW(reinterpret_cast<const wchar_t *>(root.utf16())) == DRIVE_REMOTE;
    }
#else
    Q_UNUSED(path);
#endif
    return false;
}

void showNetworkProgress(QWidget *owner, QFutureWatcherBase *watcher, const QString &message,
                         const std::function<void()> &onCancel)
{
    auto *dialog = new QProgressDialog(message, QStringLiteral("Cancel"), 0, 0, owner);
    dialog->setWindowTitle(QStringLiteral("Network operation"));
    dialog->setMinimumDuration(1000);
    QTimer::singleShot(1000, dialog, [dialog, watcher] {
        if (watcher->isRunning() && !watcher->isCanceled())
            dialog->show();
    });
    QObject::connect(dialog, &QProgressDialog::canceled, watcher, [watcher, onCancel] {
        watcher->cancel();
        if (onCancel)
            onCancel();
    });
    const auto finish = [dialog] {
        dialog->hide();
        dialog->deleteLater();
    };
    QObject::connect(watcher, &QFutureWatcherBase::canceled, dialog, finish);
    QObject::connect(watcher, &QFutureWatcherBase::finished, dialog, finish);
    QObject::connect(watcher, &QObject::destroyed, dialog, &QProgressDialog::deleteLater);
}

QString transferNetworkFile(const QString &source, const QString &destination, bool move,
                            const CancellationCheck &canceled)
{
#ifdef Q_OS_WIN
    const auto longPath = [](const QString &path) {
        const QString native = QDir::toNativeSeparators(path);
        if (native.startsWith(QStringLiteral("\\\\?\\")))
            return native;
        if (native.startsWith(QStringLiteral("\\\\")))
            return QStringLiteral("\\\\?\\UNC\\") + native.mid(2);
        return QStringLiteral("\\\\?\\") + native;
    };
    const QString from = longPath(source);
    const QString to = longPath(destination);
    const auto callback = [](LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER, LARGE_INTEGER,
                             DWORD, DWORD, HANDLE, HANDLE, LPVOID data) -> DWORD {
        return (*static_cast<CancellationCheck *>(data))() ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
    };
    CancellationCheck check = canceled;
    const auto sourceName = reinterpret_cast<const wchar_t *>(from.utf16());
    const auto targetName = reinterpret_cast<const wchar_t *>(to.utf16());
    const BOOL succeeded = move ? MoveFileWithProgressW(sourceName, targetName, callback, &check, MOVEFILE_COPY_ALLOWED)
                                : CopyFileExW(sourceName, targetName, callback, &check, nullptr, COPY_FILE_FAIL_IF_EXISTS);
    if (!succeeded)
        return QString::fromLocal8Bit(std::system_category().message(static_cast<int>(GetLastError())).c_str());
    if (move && QFileInfo::exists(source))
        return QStringLiteral("The file was copied, but its source could not be removed.");
    return {};
#else
    Q_UNUSED(canceled);
    QFile file(source);
    return (move ? file.rename(destination) : file.copy(destination)) ? QString() : file.errorString();
#endif
}
