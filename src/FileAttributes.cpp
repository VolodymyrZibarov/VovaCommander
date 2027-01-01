#include "FileAttributes.h"
#include "FileTransfer.h"
#include "NetworkTask.h"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QLabel>
#include <QVBoxLayout>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#else
#include <QFile>
#include <QGridLayout>
#include <fcntl.h>
#include <sys/stat.h>
#endif
#include <system_error>

namespace {

struct Attribute
{
    quint32 flag;
    QChar letter;
    QString label;
};

#ifdef Q_OS_WIN
const Attribute attributes[] = {
    {FILE_ATTRIBUTE_READONLY, u'r', QStringLiteral("&Read-only")},
    {FILE_ATTRIBUTE_ARCHIVE, u'a', QStringLiteral("&Archive")},
    {FILE_ATTRIBUTE_HIDDEN, u'h', QStringLiteral("&Hidden")},
    {FILE_ATTRIBUTE_SYSTEM, u's', QStringLiteral("&System")}
};

#else
const Attribute attributes[] = {
    {0400, u'r', QStringLiteral("Owner read")}, {0200, u'w', QStringLiteral("Owner write")}, {0100, u'x', QStringLiteral("Owner execute")},
    {0040, u'r', QStringLiteral("Group read")}, {0020, u'w', QStringLiteral("Group write")}, {0010, u'x', QStringLiteral("Group execute")},
    {0004, u'r', QStringLiteral("Others read")}, {0002, u'w', QStringLiteral("Others write")}, {0001, u'x', QStringLiteral("Others execute")}
};
#endif

struct Selection
{
    quint32 any = 0;
    quint32 all = ~quint32(0);
    QStringList errors;
};

QString failure(const QString &path, int error)
{
    return QDir::toNativeSeparators(path) + QStringLiteral(" — ")
        + QString::fromLocal8Bit(std::system_category().message(error));
}

bool readFlags(const QString &path, quint32 &flags, QStringList &errors)
{
#ifdef Q_OS_WIN
    flags = GetFileAttributesW(windowsLongPath(path).toStdWString().c_str());
    if (flags != INVALID_FILE_ATTRIBUTES)
        return true;
    errors.append(failure(path, GetLastError()));
#else
    struct stat info;
    if (::lstat(QFile::encodeName(path).constData(), &info) != 0)
        errors.append(failure(path, errno));
    else if (S_ISLNK(info.st_mode))
        errors.append(path + QStringLiteral(" — Cannot change permissions on a symbolic link."));
    else {
        flags = info.st_mode & 07777;
        return true;
    }
#endif
    return false;
}

} // namespace

#ifdef Q_OS_WIN
QString fileAttributeText(const QString &path)
{
    const auto flags = GetFileAttributesW(windowsLongPath(path).toStdWString().c_str());
    if (flags == INVALID_FILE_ATTRIBUTES)
        return QStringLiteral("????");
    QString text;
    for (const auto &attribute : attributes)
        text += flags & attribute.flag ? attribute.letter : QChar(u'-');
    return text;
}

#endif

void changeFileAttributes(QWidget *owner, const QFileInfoList &items, std::function<void()> refresh)
{
    if (items.isEmpty())
        return;
    const auto title = QStringLiteral("Change attributes");
    startTask<Selection>(owner, QStringLiteral("Reading attributes…"), [items](const auto &canceled) {
        Selection selection;
        for (const auto &item : items) {
            if (canceled())
                break;
            quint32 flags;
            if (!readFlags(item.absoluteFilePath(), flags, selection.errors))
                continue;
            selection.any |= flags;
            selection.all &= flags;
        }
        return selection;
    }, [=](const Selection &selection) {
        if (!selection.errors.isEmpty()) {
            reportFailures(owner, title, QStringLiteral("read"), selection.errors);
            return;
        }
        QDialog dialog(owner);
        dialog.setWindowTitle(title);
        auto *layout = new QVBoxLayout(&dialog);
        auto *heading = new QLabel(items.size() == 1 ? items.first().fileName()
            : QStringLiteral("%1 selected items").arg(items.size()));
        heading->setTextFormat(Qt::PlainText);
        heading->setWordWrap(true);
        layout->addWidget(heading);
        QList<QCheckBox *> boxes;
#ifdef Q_OS_LINUX
        auto *permissions = new QGridLayout;
        layout->addLayout(permissions);
#endif
        bool mixed = false;
        for (const auto &attribute : attributes) {
            auto *box = new QCheckBox(attribute.label);
            if (selection.all & attribute.flag)
                box->setChecked(true);
            else if (selection.any & attribute.flag) {
                box->setCheckState(Qt::PartiallyChecked);
                mixed = true;
            }
#ifdef Q_OS_WIN
            if (attribute.flag == FILE_ATTRIBUTE_ARCHIVE)
                box->setToolTip(QStringLiteral("Used by backup programs to track changes."));
            layout->addWidget(box);
#else
            permissions->addWidget(box, boxes.size() / 3, boxes.size() % 3);
#endif
            boxes.append(box);
        }
        if (mixed)
            layout->addWidget(new QLabel(QStringLiteral("A mixed check mark leaves that attribute unchanged.")));
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        layout->addWidget(buttons);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        dialog.resize(340, dialog.sizeHint().height());
        if (dialog.exec() != QDialog::Accepted)
            return;

        quint32 set = 0, clear = 0;
        for (int i = 0; i < boxes.size(); ++i) {
            const auto flag = attributes[i].flag;
            const auto state = boxes.at(i)->checkState();
            if (state == Qt::Checked && !(selection.all & flag))
                set |= flag;
            if (state == Qt::Unchecked && (selection.any & flag))
                clear |= flag;
        }
        if (!set && !clear)
            return;
        startTask<QStringList>(owner, QStringLiteral("Changing attributes…"), [=](const auto &canceled) {
            QStringList errors;
            for (const auto &item : items) {
                if (canceled())
                    break;
                const auto path = item.absoluteFilePath();
                quint32 flags;
                if (!readFlags(path, flags, errors))
                    continue;
#ifdef Q_OS_WIN
                const auto native = windowsLongPath(path).toStdWString();
                // Re-read each item so untouched flags retain their current values.
                DWORD updated = (flags | set) & ~(clear | FILE_ATTRIBUTE_NORMAL);
                if (!updated)
                    updated = FILE_ATTRIBUTE_NORMAL;
                if (updated != flags && !SetFileAttributesW(native.c_str(), updated))
                    errors.append(failure(path, GetLastError()));
#else
                const auto updated = (flags | set) & ~clear;
                if (updated != flags && ::fchmodat(AT_FDCWD, QFile::encodeName(path).constData(),
                                                   updated, AT_SYMLINK_NOFOLLOW) != 0)
                    errors.append(failure(path, errno));
#endif
            }
            return errors;
        }, [owner, title](const QStringList &errors) {
            reportFailures(owner, title, QStringLiteral("updated"), errors);
        }, {}, refresh);
    });
}
