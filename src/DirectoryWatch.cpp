#include "DirectoryWatch.h"

#ifdef Q_OS_LINUX
#include <QFile>
#include <QSocketNotifier>
#include <sys/inotify.h>
#include <unistd.h>
#elif defined(Q_OS_WIN)
#include <QDir>
#include <QWinEventNotifier>
#include <qt_windows.h>
#endif

DirectoryWatch::DirectoryWatch(const QString &path, QObject *parent, std::function<void()> changed)
    : QObject(parent)
{
#ifdef Q_OS_LINUX
    descriptor_ = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (descriptor_ < 0)
        return;
    constexpr auto events = IN_CREATE | IN_DELETE | IN_MOVE | IN_MODIFY | IN_ATTRIB
                          | IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR;
    if (inotify_add_watch(descriptor_, QFile::encodeName(path).constData(), events) < 0) {
        close(descriptor_);
        descriptor_ = -1;
        return;
    }
    // Trashing an ancestor moves the whole tree without changing the open
    // directory itself. Watch only moves and removal of each ancestor, so
    // ordinary changes in siblings never refresh this pane.
    for (auto slash = path.lastIndexOf(u'/'); slash > 0; slash = path.lastIndexOf(u'/', slash - 1)) {
        inotify_add_watch(descriptor_, QFile::encodeName(path.left(slash)).constData(),
                          IN_MOVE_SELF | IN_DELETE_SELF | IN_ONLYDIR | IN_MASK_ADD);
    }
    auto *io = new QSocketNotifier(descriptor_, QSocketNotifier::Read, this);
    connect(io, &QSocketNotifier::activated, this, [this, io, changed] {
        alignas(inotify_event) char buffer[16384];
        const auto count = read(descriptor_, buffer, sizeof(buffer));
        for (ssize_t offset = 0; offset < count;) {
            const auto *event = reinterpret_cast<const inotify_event *>(buffer + offset);
            if (event->mask & (IN_IGNORED | IN_DELETE_SELF | IN_MOVE_SELF | IN_Q_OVERFLOW)) {
                io->setEnabled(false);
                close(descriptor_);
                descriptor_ = -1;
                break;
            }
            offset += sizeof(inotify_event) + event->len;
        }
        changed();
    });
#elif defined(Q_OS_WIN)
    const auto native = QDir::toNativeSeparators(path).toStdWString();
    handle_ = FindFirstChangeNotificationW(native.c_str(), FALSE,
        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_SIZE
        | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_ATTRIBUTES);
    if (handle_ == INVALID_HANDLE_VALUE) {
        handle_ = nullptr;
        return;
    }
    auto *io = new QWinEventNotifier(handle_, this);
    connect(io, &QWinEventNotifier::activated, this, [this, io, changed] {
        if (!FindNextChangeNotification(handle_)) {
            io->setEnabled(false);
            FindCloseChangeNotification(handle_);
            handle_ = nullptr;
        }
        changed();
    });
#endif
}

bool DirectoryWatch::active() const
{
#ifdef Q_OS_LINUX
    return descriptor_ >= 0;
#elif defined(Q_OS_WIN)
    return handle_ != nullptr;
#else
    return false;
#endif
}

DirectoryWatch::~DirectoryWatch()
{
#ifdef Q_OS_LINUX
    if (active()) {
        delete findChild<QSocketNotifier *>();
        close(descriptor_);
    }
#elif defined(Q_OS_WIN)
    if (active()) {
        delete findChild<QWinEventNotifier *>();
        FindCloseChangeNotification(handle_);
    }
#endif
}
