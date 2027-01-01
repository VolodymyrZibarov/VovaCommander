#pragma once

#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <utility>

inline bool hasSelectedAncestor(const QString &path, const QSet<QString> &paths)
{
    for (qsizetype end = path.lastIndexOf(u'/'); end > 0; end = path.lastIndexOf(u'/', end - 1)) {
        if (paths.contains(path.left(end)))
            return true;
    }
    return false;
}

// Recursive operations cover a selected folder's descendants already.
inline QFileInfoList topLevelItems(QFileInfoList items)
{
    if (items.size() < 2)
        return items;
    QSet<QString> paths;
    for (const auto &item : std::as_const(items))
        paths.insert(item.absoluteFilePath());
    items.removeIf([&](const QFileInfo &item) {
        return hasSelectedAncestor(item.absoluteFilePath(), paths);
    });
    return items;
}

inline QString shortFolderPath(QString path)
{
    if (path == u"//")
        return QStringLiteral("Network");
    if (path.size() == 3 && path.endsWith(u":/") && path.front().isLetter())
        return path;
    if (path.size() > 1 && path.endsWith(u'/'))
        path.chop(1);
    // A UNC share root (//server/share) already contains three separators.
    const int rootSeparators = path.startsWith(u"//") ? 3 : 0;
    return path.count(u'/') <= rootSeparators + 2 ? path : path.section(u'/', -2);
}

inline QStringView fileExtension(QStringView name)
{
    if (name.startsWith(u"lib")) {
        static const QRegularExpression sharedLibrary(QStringLiteral(R"(\Alib.*\.(so(?:\.[0-9]+)*)\z)"),
                                                        QRegularExpression::DotMatchesEverythingOption);
        const auto match = sharedLibrary.matchView(name);
        if (match.hasMatch())
            return name.mid(match.capturedStart(1));
    }
    const qsizetype dot = name.lastIndexOf(u'.');
    return dot > 0 ? name.mid(dot + 1) : QStringView();
}

inline qsizetype renameSelectionLength(const QFileInfo &item, QStringView name)
{
    const QStringView extension = fileExtension(name);
    return item.isDir() || item.isJunction() || extension.isEmpty() ? name.size() : name.size() - extension.size() - 1;
}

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

inline bool isUnwantedSystemEntry(const QString &name)
{
    static const QRegularExpression regex(QStringLiteral(R"(^(?:!{3,}|Z{3,}|XORXOR|PUJSG)\d+(\.\w+)?$)"),
                                               QRegularExpression::CaseInsensitiveOption);
    return regex.match(name).hasMatch();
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
