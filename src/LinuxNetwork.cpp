#include "LinuxNetwork.h"

#include "UserSettings.h"

#include <QFile>
#include <QHash>
#include <QMutex>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QThread>
#include <QUrl>

#include <algorithm>
#include <cerrno>
#include <dirent.h>
#include <unistd.h>

// GIO uses this Qt keyword as a structure member.
#undef signals
#include <gio/gio.h>

namespace {

const auto connectionsKey = QStringLiteral("network/connections");

QMutex loginMutex;
QHash<QString, ServerLogin> logins;

QString loginKey(const QString &server, const QString &share)
{
    return (share.isEmpty() ? server : server + u'/' + share).toLower();
}

bool sameName(const QString &left, const QString &right)
{
    return left.compare(right, Qt::CaseInsensitive) == 0;
}

QString desktopRoot()
{
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    return (runtime.isEmpty() ? QStringLiteral("/run/user/%1").arg(getuid()) : runtime) + QStringLiteral("/gvfs/");
}

// GVfs encodes the connection in its folder name: smb-share:server=nas,share=media,user=me
NetworkShare parseDesktopShare(const QString &name)
{
    const auto prefix = QStringLiteral("smb-share:");
    if (!name.startsWith(prefix))
        return {};
    NetworkShare result;
    QString port;
    for (const auto &field : name.mid(prefix.size()).split(u',')) {
        const auto equals = field.indexOf(u'=');
        const QString key = field.left(equals);
        const QString value = QUrl::fromPercentEncoding(field.mid(equals + 1).toUtf8());
        if (key == u"server")
            result.server = value;
        else if (key == u"share")
            result.share = value;
        else if (key == u"user")
            result.user = value;
        else if (key == u"domain")
            result.domain = value;
        else if (key == u"port")
            port = value;
    }
    if (result.server.isEmpty() || result.share.isEmpty())
        return {};
    if (!port.isEmpty())
        result.server += u':' + port;
    result.path = desktopRoot() + name;
    result.desktop = true;
    return result;
}

QString unescapeMount(const QByteArray &field)
{
    QByteArray result;
    for (qsizetype i = 0; i < field.size(); ++i) {
        bool octal = false;
        const int code = field.at(i) == '\\' ? field.mid(i + 1, 3).toInt(&octal, 8) : 0;
        result += octal ? char(code) : field.at(i);
        if (octal)
            i += 3;
    }
    return QFile::decodeName(result);
}

QList<NetworkShare> kernelShares()
{
    QList<NetworkShare> result;
    QFile file(QStringLiteral("/proc/self/mountinfo"));
    if (!file.open(QIODevice::ReadOnly))
        return result;
    for (const auto &line : file.readAll().split('\n')) {
        const auto separator = line.indexOf(" - ");
        const auto target = line.left(separator).split(' ');
        const auto source = line.mid(separator + 3).split(' ');
        if (separator < 0 || target.size() < 5 || source.size() < 3 || (source[0] != "cifs" && source[0] != "smb3"))
            continue;
        const QString address = unescapeMount(source[1]);
        NetworkShare share{address.section(u'/', 2, 2), address.section(u'/', 3, 3), unescapeMount(target[4]), {}, {}};
        for (const auto &option : source[2].split(',')) {
            if (option.startsWith("username="))
                share.user = QString::fromUtf8(option.mid(9));
            else if (option.startsWith("domain="))
                share.domain = QString::fromUtf8(option.mid(7));
        }
        if (!share.server.isEmpty() && !share.share.isEmpty())
            result.append(share);
    }
    return result;
}

QString shareUri(const QString &server, const QString &share, const ServerLogin &login)
{
    const auto encoded = [](const QString &text) { return QString::fromLatin1(QUrl::toPercentEncoding(text)); };
    QString uri = QStringLiteral("smb://");
    // Without a user name, GVfs tries Kerberos and anonymous access first.
    if (!login.user.isEmpty()) {
        if (!login.domain.isEmpty())
            uri += encoded(login.domain) + u';';
        uri += encoded(login.user) + u'@';
    }
    return uri + server + u'/' + encoded(share);
}

struct MountRequest
{
    const ServerLogin &login;
    const CancellationCheck &canceled;
    GMainLoop *loop;
    GCancellable *cancellable;
    bool answered = false;
    bool loginRequired = false;
    GError *error = nullptr;
};

void answerLogin(GMountOperation *operation, const char *, const char *, const char *, GAskPasswordFlags flags,
                 gpointer data)
{
    auto &request = *static_cast<MountRequest *>(data);
    // A second question means that the server rejected the first answer.
    if (request.answered || request.login.password.isEmpty()) {
        request.loginRequired = true;
        g_mount_operation_reply(operation, G_MOUNT_OPERATION_ABORTED);
        return;
    }
    request.answered = true;
    if (flags & G_ASK_PASSWORD_NEED_USERNAME)
        g_mount_operation_set_username(operation, request.login.user.toUtf8().constData());
    if ((flags & G_ASK_PASSWORD_NEED_DOMAIN) && !request.login.domain.isEmpty())
        g_mount_operation_set_domain(operation, request.login.domain.toUtf8().constData());
    g_mount_operation_set_password(operation, request.login.password.toUtf8().constData());
    g_mount_operation_set_password_save(operation, request.login.save ? G_PASSWORD_SAVE_PERMANENTLY
                                                                      : G_PASSWORD_SAVE_NEVER);
    g_mount_operation_reply(operation, G_MOUNT_OPERATION_HANDLED);
}

void declineQuestion(GMountOperation *operation, const char *, const char *const *, gpointer)
{
    g_mount_operation_reply(operation, G_MOUNT_OPERATION_ABORTED);
}

void mountFinished(GObject *file, GAsyncResult *result, gpointer data)
{
    auto &request = *static_cast<MountRequest *>(data);
    g_file_mount_enclosing_volume_finish(G_FILE(file), result, &request.error);
    g_main_loop_quit(request.loop);
}

gboolean checkCanceled(gpointer data)
{
    const auto &request = *static_cast<MountRequest *>(data);
    if (request.canceled())
        g_cancellable_cancel(request.cancellable);
    return G_SOURCE_CONTINUE;
}

QString takeError(GError *error)
{
    const QString text = error ? QString::fromUtf8(error->message) : QString();
    g_clear_error(&error);
    return text;
}

QString takeMountError(GError *error)
{
    if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED))
        return takeError(error);
    g_error_free(error);
    return QStringLiteral("Windows shares need GVfs. Install gvfs-backends and gvfs-fuse.");
}

// The calling worker thread runs its own event loop so the login answers never touch the UI thread.
// The caller must have made its context the thread default.
ShareAccess mountLocation(GFile *file, GMainContext *context, const ServerLogin &login, const CancellationCheck &canceled)
{
    auto *loop = g_main_loop_new(context, FALSE);
    auto *cancellable = g_cancellable_new();
    auto *operation = g_mount_operation_new();
    MountRequest request{login, canceled, loop, cancellable};
    g_signal_connect(operation, "ask-password", G_CALLBACK(answerLogin), &request);
    g_signal_connect(operation, "ask-question", G_CALLBACK(declineQuestion), nullptr);
    auto *timer = g_timeout_source_new(100);
    g_source_set_callback(timer, checkCanceled, &request, nullptr);
    g_source_attach(timer, context);
    g_file_mount_enclosing_volume(file, G_MOUNT_MOUNT_NONE, operation, cancellable, mountFinished, &request);
    g_main_loop_run(loop);
    g_source_destroy(timer);
    g_source_unref(timer);
    // A late question must not reach this finished request.
    g_signal_handlers_disconnect_by_data(operation, &request);
    g_object_unref(operation);
    g_object_unref(cancellable);
    g_main_loop_unref(loop);

    ShareAccess result;
    if (request.loginRequired) {
        g_clear_error(&request.error);
        result.loginRequired = true;
        result.error = request.answered ? QStringLiteral("The server did not accept this user name or password.")
                                        : QStringLiteral("The server requires a user name and password.");
    } else if (g_error_matches(request.error, G_IO_ERROR, G_IO_ERROR_ALREADY_MOUNTED)) {
        g_clear_error(&request.error);
    } else {
        result.error = takeMountError(request.error);
    }
    return result;
}

class WorkerContext
{
public:
    WorkerContext() : context(g_main_context_new()) { g_main_context_push_thread_default(context); }
    ~WorkerContext()
    {
        g_main_context_pop_thread_default(context);
        g_main_context_unref(context);
    }
    Q_DISABLE_COPY_MOVE(WorkerContext)

    GMainContext *const context;
};

NetworkShare mountedShare(const QString &server, const QString &share)
{
    for (const auto &item : LinuxNetwork::mountedShares()) {
        if (sameName(item.server, server) && sameName(item.share, share))
            return item;
    }
    return {};
}

// Drop a password that failed, but keep the name to fill in the next prompt.
// Another share can still use the server's login.
void rejectLogin(const QString &server, const QString &share, const ServerLogin &login)
{
    const QMutexLocker lock(&loginMutex);
    if (login.user.isEmpty())
        logins.remove(loginKey(server, share));
    else
        logins.insert(loginKey(server, share), {login.user, login.domain, {}});
}

void writeConnections(const QList<ServerConnection> &connections)
{
    auto settings = userSettings();
    settings.remove(connectionsKey);
    settings.beginWriteArray(connectionsKey, int(connections.size()));
    for (int i = 0; i < connections.size(); ++i) {
        settings.setArrayIndex(i);
        settings.setValue(QStringLiteral("address"), connections.at(i).address);
        settings.setValue(QStringLiteral("user"), connections.at(i).user);
        settings.setValue(QStringLiteral("domain"), connections.at(i).domain);
    }
    settings.endArray();
}

}

QList<NetworkShare> LinuxNetwork::mountedShares()
{
    QList<NetworkShare> result;
    // Read names only. Examining an entry could wait for its server.
    if (auto *folder = opendir(QFile::encodeName(desktopRoot()).constData())) {
        while (const auto *entry = readdir(folder)) {
            const auto share = parseDesktopShare(QFile::decodeName(entry->d_name));
            if (!share.server.isEmpty())
                result.append(share);
        }
        closedir(folder);
    }
    return result + kernelShares();
}

QStringList LinuxNetwork::connectedServers()
{
    QStringList result;
    for (const auto &share : mountedShares()) {
        if (!result.contains(share.server, Qt::CaseInsensitive))
            result.append(share.server);
    }
    result.sort(Qt::CaseInsensitive);
    return result;
}

NetworkShare LinuxNetwork::shareForPath(const QString &path)
{
    const QString root = desktopRoot();
    if (path.startsWith(root))
        return parseDesktopShare(path.mid(root.size()).section(u'/', 0, 0));
    if (!path.startsWith(u'/') || path.startsWith(QStringLiteral("//")))
        return {};
    NetworkShare result;
    for (const auto &share : kernelShares()) {
        if (share.path.size() > result.path.size() && (path == share.path || path.startsWith(share.path + u'/')))
            result = share;
    }
    return result;
}

bool LinuxNetwork::onDesktopShare(const QString &path)
{
    return path.startsWith(desktopRoot() + QStringLiteral("smb-share:"));
}

bool LinuxNetwork::isMounted(const NetworkShare &share)
{
    const auto mounted = mountedShares();
    return std::any_of(mounted.cbegin(), mounted.cend(), [&](const auto &item) { return item.path == share.path; });
}

QString LinuxNetwork::displayPath(const QString &path)
{
    if (!path.startsWith(desktopRoot()))
        return path;
    const auto share = shareForPath(path);
    return share.desktop ? QStringLiteral("//") + share.server + u'/' + share.share + path.mid(share.path.size()) : path;
}

QString LinuxNetwork::addressPath(const QString &address)
{
    QString text = address.trimmed();
    if (text.startsWith(QStringLiteral("smb:"), Qt::CaseInsensitive))
        text = QUrl::fromPercentEncoding(text.mid(4).toUtf8());
    else if (text.contains(QStringLiteral("://")))
        return {};
    text.replace(u'\\', u'/');
    const QStringList parts = text.split(u'/', Qt::SkipEmptyParts);
    static const QRegularExpression invalid(QStringLiteral(R"([\s@;?#%,=])"));
    if (parts.isEmpty() || parts.first().contains(invalid) || parts.contains(QStringLiteral("..")))
        return {};
    return QStringLiteral("//") + parts.join(u'/');
}

ShareAccess LinuxNetwork::listShares(const QString &server, const CancellationCheck &canceled)
{
    const auto login = knownLogin(server, {});
    const WorkerContext worker;
    auto *file = g_file_new_for_uri(shareUri(server, {}, login).toUtf8().constData());
    const auto release = qScopeGuard([file] { g_object_unref(file); });
    auto result = mountLocation(file, worker.context, login, canceled);
    if (result.loginRequired)
        rejectLogin(server, {}, login);
    if (result.error.isEmpty() && !canceled()) {
        GError *error = nullptr;
        auto *children = g_file_enumerate_children(file, G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME,
                                                   G_FILE_QUERY_INFO_NONE, nullptr, &error);
        while (children && !error && !canceled()) {
            auto *info = g_file_enumerator_next_file(children, nullptr, &error);
            if (!info)
                break;
            const QString name = QString::fromUtf8(g_file_info_get_display_name(info));
            if (!name.endsWith(u'$'))
                result.names.append(name);
            g_object_unref(info);
        }
        if (children)
            g_object_unref(children);
        result.error = takeMountError(error);
    }
    // Keep connected shares reachable when the server refuses to list them.
    for (const auto &share : mountedShares()) {
        if (sameName(share.server, server) && !result.names.contains(share.share, Qt::CaseInsensitive))
            result.names.append(share.share);
    }
    result.path = QStringLiteral("//") + server;
    return result;
}

ShareAccess LinuxNetwork::openShare(const QString &server, const QString &share, const CancellationCheck &canceled)
{
    if (const auto mounted = mountedShare(server, share); !mounted.path.isEmpty())
        return {mounted.path, {}, {}};
    const auto login = knownLogin(server, share);
    ShareAccess result;
    {
        const WorkerContext worker;
        auto *file = g_file_new_for_uri(shareUri(server, share, login).toUtf8().constData());
        result = mountLocation(file, worker.context, login, canceled);
        g_object_unref(file);
    }
    if (result.loginRequired)
        rejectLogin(server, share, login);
    if (!result.error.isEmpty())
        return result;

    // The folder can appear shortly after GVfs reports the mount. After a quick reconnection,
    // reading it fails with an I/O error for about two seconds.
    for (int attempt = 0; attempt < 50 && !canceled(); ++attempt) {
        if (attempt)
            QThread::msleep(100);
        result.path = mountedShare(server, share).path;
        if (result.path.isEmpty())
            continue;
        if (auto *folder = opendir(QFile::encodeName(result.path).constData())) {
            closedir(folder);
            break;
        }
        if (errno != EIO)
            break;
    }
    if (result.path.isEmpty()) {
        result.error = QStringLiteral("The share is connected but has no folder. Install gvfs-fuse.");
        return result;
    }
    // Offer the first working login to the server's other shares.
    if (!login.password.isEmpty()) {
        const QMutexLocker lock(&loginMutex);
        if (!logins.contains(loginKey(server, {})))
            logins.insert(loginKey(server, {}), login);
    }
    return result;
}

ShareFolder LinuxNetwork::readFolder(const QString &path, const CancellationCheck &canceled)
{
    ShareFolder result;
    const WorkerContext worker;
    // GVfs recognizes its own folder and talks to the share directly.
    auto *folder = g_file_new_for_path(QFile::encodeName(path).constData());
    GError *error = nullptr;
    auto *children = g_file_enumerate_children(folder,
        "standard::name,standard::type,standard::size,standard::allocated-size,time::modified,access::can-read,access::can-write,access::can-execute",
        G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, nullptr, &error);
    while (children && !error && !canceled()) {
        auto *info = g_file_enumerator_next_file(children, nullptr, &error);
        if (!info)
            break;
        // The mounted folder also grants access unless the server denies it.
        const auto allowed = [info](const char *attribute) {
            return !g_file_info_has_attribute(info, attribute) || g_file_info_get_attribute_boolean(info, attribute);
        };
        ShareFolder::Entry entry;
        entry.name = QFile::decodeName(g_file_info_get_name(info));
        const auto type = GFileType(g_file_info_get_attribute_uint32(info, G_FILE_ATTRIBUTE_STANDARD_TYPE));
        auto &details = entry.details;
        details.folder = type == G_FILE_TYPE_DIRECTORY;
        details.file = type == G_FILE_TYPE_REGULAR;
        details.size = qint64(g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_STANDARD_SIZE));
        details.allocated = g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_ALLOCATED_SIZE)
            ? qint64(g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_STANDARD_ALLOCATED_SIZE))
            : (details.size + 511) / 512 * 512;
        details.modified = QDateTime::fromSecsSinceEpoch(
            qint64(g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_TIME_MODIFIED)));
        const bool execute = allowed(G_FILE_ATTRIBUTE_ACCESS_CAN_EXECUTE);
        details.executable = details.file && execute;
        details.attributes = QStringLiteral("%1%2%3%4------").arg(details.folder ? u'd' : details.file ? u'-' : u'?')
            .arg(allowed(G_FILE_ATTRIBUTE_ACCESS_CAN_READ) ? u'r' : u'-')
            .arg(allowed(G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE) ? u'w' : u'-').arg(execute ? u'x' : u'-');
        result.entries.append(entry);
        g_object_unref(info);
    }
    if (children)
        g_object_unref(children);
    g_object_unref(folder);
    if (error) {
        result.accessible = g_error_matches(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
        // GVfs can briefly answer for a mount that has already gone.
        result.disconnected = error->domain == G_DBUS_ERROR || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_NOT_MOUNTED)
            || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CLOSED);
        result.error = QString::fromUtf8(error->message);
        g_error_free(error);
    }
    return result;
}

QString LinuxNetwork::removeItem(const QString &path)
{
    auto *item = g_file_new_for_path(QFile::encodeName(path).constData());
    GError *error = nullptr;
    g_file_delete(item, nullptr, &error);
    g_object_unref(item);
    return takeError(error);
}

QString LinuxNetwork::makeFolder(const QString &path)
{
    auto *folder = g_file_new_for_path(QFile::encodeName(path).constData());
    GError *error = nullptr;
    g_file_make_directory(folder, nullptr, &error);
    g_object_unref(folder);
    return takeError(error);
}

QString LinuxNetwork::copyFile(const QString &source, const QString &destination, const CancellationCheck &canceled,
                               const std::function<void(qint64)> &progress)
{
    GError *error = nullptr;
    auto *from = g_file_new_for_path(QFile::encodeName(source).constData());
    auto *input = G_INPUT_STREAM(g_file_read(from, nullptr, &error));
    g_object_unref(from);
    if (!input)
        return takeError(error);
    const bool local = !onDesktopShare(destination);
    auto *to = g_file_new_for_path(QFile::encodeName(destination).constData());
    auto *output = G_OUTPUT_STREAM(g_file_create(to, local ? G_FILE_CREATE_PRIVATE : G_FILE_CREATE_NONE, nullptr, &error));
    if (output) {
        QByteArray buffer(1024 * 1024, Qt::Uninitialized);
        qint64 copied = 0;
        while (!canceled()) {
            const auto count = g_input_stream_read(input, buffer.data(), gsize(buffer.size()), nullptr, &error);
            if (count <= 0
                || !g_output_stream_write_all(output, buffer.constData(), gsize(count), nullptr, nullptr, &error))
                break;
            copied += count;
            progress(copied);
        }
        // Closing sends the remaining data, so it can fail too.
        g_output_stream_close(output, nullptr, error ? nullptr : &error);
        g_object_unref(output);
        if (error || canceled()) {
            g_file_delete(to, nullptr, nullptr);
        } else if (local) {
            // Shares have no Unix permissions. Use those their mounted folder shows.
            QFile::setPermissions(destination, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        }
    }
    g_object_unref(to);
    g_object_unref(input);
    return takeError(error);
}

void LinuxNetwork::setLogin(const QString &server, const QString &share, const ServerLogin &login)
{
    const QMutexLocker lock(&loginMutex);
    logins.insert(loginKey(server, share), login);
}

ServerLogin LinuxNetwork::knownLogin(const QString &server, const QString &share)
{
    {
        const QMutexLocker lock(&loginMutex);
        for (const auto &key : {loginKey(server, share), loginKey(server, {})}) {
            if (const auto found = logins.constFind(key); found != logins.cend())
                return *found;
        }
    }
    // A known user name lets GVfs find the matching password in the keyring.
    for (const auto &item : mountedShares()) {
        if (sameName(item.server, server) && !item.user.isEmpty())
            return {item.user, item.domain, {}};
    }
    for (const auto &item : savedConnections()) {
        if (sameName(item.address.section(u'/', 0, 0), server) && !item.user.isEmpty())
            return {item.user, item.domain, {}};
    }
    return {};
}

QList<ServerConnection> LinuxNetwork::savedConnections()
{
    QList<ServerConnection> result;
    auto settings = userSettings();
    const int count = settings.beginReadArray(connectionsKey);
    for (int i = 0; i < count; ++i) {
        settings.setArrayIndex(i);
        result.append({settings.value(QStringLiteral("address")).toString(),
                       settings.value(QStringLiteral("user")).toString(),
                       settings.value(QStringLiteral("domain")).toString()});
    }
    settings.endArray();
    return result;
}

void LinuxNetwork::saveConnection(const QString &address)
{
    const auto login = knownLogin(address.section(u'/', 0, 0), address.section(u'/', 1, 1));
    auto connections = savedConnections();
    connections.removeIf([&](const ServerConnection &item) { return sameName(item.address, address); });
    connections.prepend({address, login.user, login.domain});
    writeConnections(connections);
}

void LinuxNetwork::removeConnection(const QString &address)
{
    auto connections = savedConnections();
    connections.removeIf([&](const ServerConnection &item) { return sameName(item.address, address); });
    writeConnections(connections);
}
