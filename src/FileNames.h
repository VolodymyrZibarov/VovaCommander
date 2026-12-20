#pragma once

#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

#ifdef Q_OS_WIN
inline bool executableName(const QString &name)
{
    static const QSet<QString> extensions = {
        QStringLiteral("exe"), QStringLiteral("com"), QStringLiteral("bat"), QStringLiteral("cmd"),
        QStringLiteral("scr"), QStringLiteral("ps1"), QStringLiteral("vbs"), QStringLiteral("vbe"),
        QStringLiteral("js"), QStringLiteral("jse"), QStringLiteral("wsf"), QStringLiteral("wsh"),
        QStringLiteral("msc")
    };
    const auto dot = name.lastIndexOf(u'.');
    return dot > 0 && extensions.contains(name.mid(dot + 1).toLower());
}
#endif

inline bool executableFile(const QFileInfo &item)
{
#ifdef Q_OS_WIN
    return executableName(item.fileName()) && item.isFile();
#else
    return item.isFile() && item.permissions().testAnyFlags(QFile::ExeOwner | QFile::ExeGroup | QFile::ExeOther);
#endif
}

inline bool validName(const QString &name)
{
    if (name.isEmpty() || name == QStringLiteral(".") || name == QStringLiteral("..")
        || name.contains(u'/') || name.contains(u'\0')) {
        return false;
    }
#ifdef Q_OS_WIN
    static const QRegularExpression invalidCharacters(QStringLiteral(R"([<>:"\\|?*\x01-\x1f])"));
    static const QRegularExpression reservedNames(
        QStringLiteral(R"(^(CON|PRN|AUX|NUL|COM[1-9\x{b9}\x{b2}\x{b3}]|LPT[1-9\x{b9}\x{b2}\x{b3}])$)"),
        QRegularExpression::CaseInsensitiveOption);
    return !name.endsWith(u'.') && !name.endsWith(u' ')
        && !name.contains(invalidCharacters)
        && !name.section(u'.', 0, 0).trimmed().contains(reservedNames);
#else
    return true;
#endif
}
