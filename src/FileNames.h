#pragma once

#include <QRegularExpression>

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
