#pragma once

#include <QString>

class QWidget;

// Returns the //server or //server/share path to open, or an empty string when canceled.
QString askServerConnection(QWidget *parent);

// Asks for another login after a server rejected the current one.
bool askServerLogin(QWidget *parent, const QString &server, const QString &share, const QString &reason);
