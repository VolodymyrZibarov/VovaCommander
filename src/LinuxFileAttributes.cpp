#include "FileAttributes.h"

#include <QFile>
#include <sys/stat.h>

namespace {

QChar fileType(mode_t mode)
{
    switch (mode & S_IFMT) {
    case S_IFREG: return u'-';
    case S_IFDIR: return u'd';
    case S_IFLNK: return u'l';
    case S_IFCHR: return u'c';
    case S_IFBLK: return u'b';
    case S_IFIFO: return u'p';
    case S_IFSOCK: return u's';
    default: return u'?';
    }
}

} // namespace

QString fileAttributeText(const QString &path)
{
    struct stat info;
    if (::lstat(QFile::encodeName(path).constData(), &info) != 0)
        return QString(10, u'?');

    const mode_t mode = info.st_mode;
    QString text = QStringLiteral("-rwxrwxrwx");
    text[0] = fileType(mode);
    for (int i = 0; i < 9; ++i) {
        if (!(mode & (0400 >> i)))
            text[i + 1] = u'-';
    }
    if (mode & S_ISUID)
        text[3] = mode & S_IXUSR ? u's' : u'S';
    if (mode & S_ISGID)
        text[6] = mode & S_IXGRP ? u's' : u'S';
    if (mode & S_ISVTX)
        text[9] = mode & S_IXOTH ? u't' : u'T';
    return text;
}
