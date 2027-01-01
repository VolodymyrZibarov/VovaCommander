#include "NetworkTask.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProgressDialog>
#include <QScopeGuard>
#include <QTimer>
#ifdef Q_OS_WIN
#include "UserSettings.h"
#include <qt_windows.h>
#include <lm.h>
#elif defined(Q_OS_LINUX)
#include "LinuxNetwork.h"
#include <cerrno>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif
#include <system_error>

#ifdef Q_OS_WIN
QString windowsLongPath(const QString &path)
{
    const QString native = QDir::toNativeSeparators(path);
    if (native.startsWith(QStringLiteral("\\\\?\\")))
        return native;
    if (native.startsWith(QStringLiteral("\\\\")))
        return QStringLiteral("\\\\?\\UNC\\") + native.mid(2);
    return QStringLiteral("\\\\?\\") + native;
}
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
#elif defined(Q_OS_LINUX)
    return path.startsWith(QStringLiteral("//")) || !LinuxNetwork::shareForPath(path).path.isEmpty();
#else
    Q_UNUSED(path);
#endif
    return false;
}

bool isNetworkContainer(const QString &path)
{
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    return path.startsWith(QStringLiteral("//")) && path.indexOf(u'/', 2) < 0;
#else
    Q_UNUSED(path);
    return false;
#endif
}

#ifdef Q_OS_WIN
namespace {
const auto serversKey = QStringLiteral("network/servers");

QString serverName(const QString &path)
{
    if (!path.startsWith(QStringLiteral("//")))
        return {};
    const auto name = path.section(u'/', 2, 2);
    return name == u"?" || name == u"." || name == u".." ? QString() : name;
}
}
#endif

bool listsInOneRequest(const QString &path)
{
#ifdef Q_OS_LINUX
    return LinuxNetwork::onDesktopShare(path);
#else
    Q_UNUSED(path);
    return false;
#endif
}

ShareFolder readShareFolder(const QString &path, const CancellationCheck &canceled)
{
#ifdef Q_OS_LINUX
    return LinuxNetwork::readFolder(path, canceled);
#else
    Q_UNUSED(path);
    Q_UNUSED(canceled);
    return {};
#endif
}

void rememberNetworkServer(const QString &path)
{
#ifdef Q_OS_WIN
    const auto server = serverName(path);
    if (server.isEmpty())
        return;
    auto settings = userSettings();
    auto servers = settings.value(serversKey).toStringList();
    if (!servers.contains(server, Qt::CaseInsensitive)) {
        servers.append(server);
        settings.setValue(serversKey, servers);
    }
#else
    Q_UNUSED(path);
#endif
}

QStringList networkChildren(const QString &path, const CancellationCheck &canceled, QString &error)
{
    QStringList names;
#ifdef Q_OS_WIN
    const bool computers = path == u"//";
    if (computers)
        names = userSettings().value(serversKey).toStringList();
    QString server = QDir::toNativeSeparators(path);
    DWORD resume = 0;
    NET_API_STATUS status;
    do {
        if (canceled())
            return {};
        LPBYTE data = nullptr;
        DWORD count = 0, total = 0;
        // Only query the local connection list or the explicitly opened PC.
        status = computers
            ? NetUseEnum(nullptr, 0, &data, MAX_PREFERRED_LENGTH, &count, &total, &resume)
            : NetShareEnum(reinterpret_cast<LPWSTR>(server.data()), 1, &data, MAX_PREFERRED_LENGTH,
                           &count, &total, &resume);
        if (status == NERR_Success || status == ERROR_MORE_DATA) {
            for (DWORD i = 0; i < count && !canceled(); ++i) {
                if (computers) {
                    const auto &use = reinterpret_cast<USE_INFO_0 *>(data)[i];
                    const auto name = serverName(QDir::fromNativeSeparators(QString::fromWCharArray(use.ui0_remote)));
                    if (!name.isEmpty() && !names.contains(name, Qt::CaseInsensitive))
                        names.append(name);
                } else {
                    const auto &share = reinterpret_cast<SHARE_INFO_1 *>(data)[i];
                    const auto name = QString::fromWCharArray(share.shi1_netname);
                    if ((share.shi1_type & STYPE_MASK) == STYPE_DISKTREE && !name.endsWith(u'$'))
                        names.append(name);
                }
            }
        } else if (!computers) {
            error = QString::fromLocal8Bit(std::system_category().message(status));
        }
        if (data)
            NetApiBufferFree(data);
    } while (status == ERROR_MORE_DATA);
#elif defined(Q_OS_LINUX)
    if (path == u"//")
        return LinuxNetwork::connectedServers();
    const auto result = LinuxNetwork::listShares(path.mid(2), canceled);
    names = result.names;
    error = result.error;
#else
    Q_UNUSED(path);
    Q_UNUSED(canceled);
    Q_UNUSED(error);
#endif
    return names;
}

QProgressDialog *createOperationProgress(QWidget *owner, const QString &title, const QString &message)
{
    auto *dialog = new QProgressDialog(message, QStringLiteral("Cancel"), 0, 0, owner);
    dialog->setWindowTitle(title);
    dialog->setMinimumDuration(1000);
    return dialog;
}

void showNetworkProgress(QWidget *owner, QFutureWatcherBase *watcher, const QString &message,
                         const std::function<void()> &onCancel)
{
    auto *dialog = createOperationProgress(owner, QStringLiteral("Network operation"), message);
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

#ifdef Q_OS_WIN
bool isReadOnlyFile(const QString &path)
{
    const auto attributes = GetFileAttributesW(windowsLongPath(path).toStdWString().c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_READONLY)
        && !(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}

QString withReadOnlyCleared(const QString &path, const std::function<bool()> &retry, const QString &movedTo)
{
    BY_HANDLE_FILE_INFORMATION original{};
    const auto change = [&](const QString &name, bool restore) -> QString {
        const auto failure = [&](DWORD code) {
            return QStringLiteral("Cannot change the read-only attribute of %1. %2")
                .arg(QDir::toNativeSeparators(name), QString::fromLocal8Bit(std::system_category().message(code)));
        };
        const HANDLE file = CreateFileW(windowsLongPath(name).toStdWString().c_str(),
            FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return failure(GetLastError());
        const auto close = qScopeGuard([file] { CloseHandle(file); });
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(file, &info))
            return failure(GetLastError());
        if ((info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
            || (!restore && !(info.dwFileAttributes & FILE_ATTRIBUTE_READONLY))
            || (restore && (original.dwVolumeSerialNumber != info.dwVolumeSerialNumber
                || original.nFileIndexHigh != info.nFileIndexHigh || original.nFileIndexLow != info.nFileIndexLow)))
            return QStringLiteral("The file changed during the read-only operation.");
        if (!restore)
            original = info;
        FILE_BASIC_INFO change{};
        change.FileAttributes = info.dwFileAttributes & ~(FILE_ATTRIBUTE_NORMAL | FILE_ATTRIBUTE_READONLY);
        if (restore)
            change.FileAttributes |= FILE_ATTRIBUTE_READONLY;
        if (!change.FileAttributes)
            change.FileAttributes = FILE_ATTRIBUTE_NORMAL;
        if (!SetFileInformationByHandle(file, FileBasicInfo, &change, sizeof(change)))
            return failure(GetLastError());
        return {};
    };
    // Even a shared open handle can prevent Windows from replacing a file.
    if (const auto error = change(path, false); !error.isEmpty())
        return error;
    if (!retry())
        return change(path, true);
    return movedTo.isEmpty() ? QString() : change(movedTo, true);
}
#endif

RenameAttempt tryDirectRename(const QString &source, const QString &destination, bool replace)
{
#ifdef Q_OS_WIN
    const QString from = windowsLongPath(source);
    const QString to = windowsLongPath(destination);
    if (MoveFileExW(reinterpret_cast<const wchar_t *>(from.utf16()),
                    reinterpret_cast<const wchar_t *>(to.utf16()), replace ? MOVEFILE_REPLACE_EXISTING : 0)) {
        return {RenameStatus::Renamed, {}};
    }
    const DWORD error = GetLastError();
    if (error == ERROR_NOT_SAME_DEVICE || error == ERROR_NOT_SUPPORTED)
        return {RenameStatus::CopyRequired, {}};
    return {RenameStatus::Failed, QString::fromLocal8Bit(std::system_category().message(int(error)).c_str())};
#elif defined(Q_OS_LINUX) && defined(SYS_renameat2)
    const QByteArray from = QFile::encodeName(source);
    const QByteArray to = QFile::encodeName(destination);
    if (::syscall(SYS_renameat2, AT_FDCWD, from.constData(), AT_FDCWD, to.constData(), replace ? 0 : RENAME_NOREPLACE) == 0)
        return {RenameStatus::Renamed, {}};
    const int error = errno;
    if (error == EXDEV || error == ENOSYS || error == EINVAL || error == EOPNOTSUPP)
        return {RenameStatus::CopyRequired, {}};
    return {RenameStatus::Failed, QString::fromLocal8Bit(std::generic_category().message(error).c_str())};
#else
    Q_UNUSED(source);
    Q_UNUSED(destination);
    Q_UNUSED(replace);
    return {RenameStatus::CopyRequired, {}};
#endif
}

QString removeFile(const QString &path)
{
#ifdef Q_OS_LINUX
    if (LinuxNetwork::onDesktopShare(path))
        return LinuxNetwork::removeItem(path);
#endif
    QFile file(path);
    return file.remove() ? QString() : file.errorString();
}

QString removeFolder(const QString &path)
{
#ifdef Q_OS_LINUX
    if (LinuxNetwork::onDesktopShare(path))
        return LinuxNetwork::removeItem(path);
#endif
    return QDir().rmdir(path) ? QString() : QStringLiteral("Cannot remove folder. Check permissions and remaining contents.");
}

QString createFolder(const QString &path)
{
#ifdef Q_OS_LINUX
    if (LinuxNetwork::onDesktopShare(path))
        return LinuxNetwork::makeFolder(path);
#endif
    return QDir().mkdir(path) ? QString() : QStringLiteral("Cannot create the destination folder.");
}

QString transferFile(const QString &source, const QString &destination,
                     const CancellationCheck &canceled, const std::function<void(qint64)> &progress)
{
    if (canceled())
        return {};
#ifdef Q_OS_WIN
    const QString from = windowsLongPath(source);
    const QString to = windowsLongPath(destination);
    struct Callbacks {
        const CancellationCheck &canceled;
        const std::function<void(qint64)> &progress;
    } callbacks{canceled, progress};
    const auto callback = [](LARGE_INTEGER, LARGE_INTEGER bytes, LARGE_INTEGER, LARGE_INTEGER,
                             DWORD, DWORD, HANDLE, HANDLE, LPVOID data) -> DWORD {
        const auto &callbacks = *static_cast<Callbacks *>(data);
        if (callbacks.canceled())
            return PROGRESS_CANCEL;
        callbacks.progress(bytes.QuadPart);
        return callbacks.canceled() ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
    };
    const auto sourceName = reinterpret_cast<const wchar_t *>(from.utf16());
    const auto targetName = reinterpret_cast<const wchar_t *>(to.utf16());
    if (!CopyFileExW(sourceName, targetName, callback, &callbacks, nullptr, COPY_FILE_FAIL_IF_EXISTS))
        return QString::fromLocal8Bit(std::system_category().message(static_cast<int>(GetLastError())).c_str());
    return {};
#else
#ifdef Q_OS_LINUX
    if (LinuxNetwork::onDesktopShare(source) || LinuxNetwork::onDesktopShare(destination))
        return LinuxNetwork::copyFile(source, destination, canceled, progress);
#endif
    QFile file(source);
    if (!file.open(QIODevice::ReadOnly))
        return file.errorString();
    QFile output(destination);
    if (!output.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return output.errorString();
    auto cleanup = qScopeGuard([&] { output.remove(); });
    if (!output.setPermissions(file.permissions())) {
        // Network shares can lack Unix permissions. GVfs always rejects them.
        if (!isNetworkPath(destination))
            return output.errorString();
        output.unsetError();
    }
    QByteArray buffer(1024 * 1024, Qt::Uninitialized);
    qint64 copied = 0;
    while (!canceled()) {
        const qint64 count = file.read(buffer.data(), buffer.size());
        if (count < 0)
            return file.errorString();
        if (count == 0)
            break;
        if (output.write(buffer.constData(), count) != count)
            return output.errorString();
        copied += count;
        progress(copied);
    }
    if (canceled())
        return {};
    if (!output.flush())
        return output.errorString();
    output.close();
    if (output.error() != QFileDevice::NoError)
        return output.errorString();
    cleanup.dismiss();
    return {};
#endif
}
