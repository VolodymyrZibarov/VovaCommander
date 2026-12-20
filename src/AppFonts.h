#pragma once

#include <QFontDatabase>

namespace AppFonts {

inline QFont fileList(QFont font)
{
    font.setWeight(QFont::DemiBold);
    return font;
}

inline QFont preview()
{
    auto font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
#ifdef Q_OS_WIN
    // Retain the system fixed font size. Cascadia Mono exposes its medium
    // weight through the variable font axis rather than a named style.
    if (QFontDatabase::hasFamily(QStringLiteral("Cascadia Mono"))) {
        font.setFamily(QStringLiteral("Cascadia Mono"));
        font.setStyleName({});
        font.setWeight(QFont::Medium);
        font.setVariableAxis("wght", 500);
    } else if (QFontDatabase::hasFamily(QStringLiteral("Consolas"))) {
        font.setFamily(QStringLiteral("Consolas"));
        font.setStyleName({});
    }
#endif
    return font;
}

} // namespace AppFonts
