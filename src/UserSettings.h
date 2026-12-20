#pragma once

#include <QSettings>

inline QSettings userSettings()
{
    return QSettings(QSettings::defaultFormat(), QSettings::UserScope,
                     QStringLiteral("VovaCommander"), QStringLiteral("VovaCommander"));
}

inline const QString folderSizeLinksKey = QStringLiteral("navigation/folderSizeLinks");
