#pragma once

#include "NetworkTask.h"

#include <QList>
#include <QString>
#include <QStringList>

// SMB servers and shares on Linux. Servers and the server list are virtual folders named
// //server and //, as on Windows. An opened share is an ordinary folder at its mount point.
// A server name may carry a port, as in "nas:1445".
struct NetworkShare
{
    QString server;
    QString share;
    QString path;
    QString user;
    QString domain;
    bool desktop = false; // Mounted through GVfs instead of the kernel.
};

struct ServerLogin
{
    QString user;
    QString domain;
    QString password;
    bool save = false;
};

struct ServerConnection
{
    QString address;
    QString user;
    QString domain;
};

struct ShareAccess
{
    QString path;
    QStringList names;
    QString error;
    bool loginRequired = false;
};

namespace LinuxNetwork {

// These read local mount tables and never contact a server.
QList<NetworkShare> mountedShares();
QStringList connectedServers();
NetworkShare shareForPath(const QString &path);
bool onDesktopShare(const QString &path);
bool isMounted(const NetworkShare &share);
QString displayPath(const QString &path);

// Accepts server, server/share, //server/share, \\server\share and smb:// addresses.
// Returns //server or //server/share/folder, or an empty string for an invalid address.
QString addressPath(const QString &address);

// Blocking calls for worker threads.
ShareAccess listShares(const QString &server, const CancellationCheck &canceled);
ShareAccess openShare(const QString &server, const QString &share, const CancellationCheck &canceled);

// Ask GVfs directly for items on its shares. The mounted folder adds several lookups to each request.
// These return an error or an empty string.
QString removeItem(const QString &path); // A file or an empty folder.
QString makeFolder(const QString &path);
// Creates a new file. Either path can be local. Removes the unfinished file on failure or cancellation.
QString copyFile(const QString &source, const QString &destination, const CancellationCheck &canceled,
                 const std::function<void(qint64)> &progress);
ShareFolder readFolder(const QString &path, const CancellationCheck &canceled);

// Logins stay in memory. GVfs writes saved passwords to the desktop keyring.
void setLogin(const QString &server, const QString &share, const ServerLogin &login);
ServerLogin knownLogin(const QString &server, const QString &share);

QList<ServerConnection> savedConnections();
void saveConnection(const QString &address);
void removeConnection(const QString &address);

}
