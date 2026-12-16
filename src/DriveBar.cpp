#include "DriveBar.h"

#include "NetworkTask.h"

#include <QDir>
#include <QHBoxLayout>
#include <QMenu>
#include <QStorageInfo>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QTimer>
#include <QToolButton>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <winnetwk.h>
#endif

namespace {

QString driveName(const QString &path)
{
    const QStorageInfo storage(path);
    if (!storage.name().isEmpty())
        return storage.name();
#ifdef Q_OS_WIN
    const auto root = QDir::toNativeSeparators(path).toStdWString();
    switch (GetDriveTypeW(root.c_str())) {
    case DRIVE_REMOTE: {
        wchar_t remote[1024];
        DWORD length = DWORD(std::size(remote));
        if (WNetGetConnectionW(root.substr(0, 2).c_str(), remote, &length) == NO_ERROR) {
            const QString share = QDir::fromNativeSeparators(QString::fromWCharArray(remote));
            return share.section(u'/', -1, -1, QString::SectionSkipEmpty);
        }
        return QStringLiteral("Network drive");
    }
    case DRIVE_FIXED: return QStringLiteral("Local disk");
    case DRIVE_REMOVABLE: return QStringLiteral("Removable");
    case DRIVE_CDROM: return QStringLiteral("Optical drive");
    default: break;
    }
#endif
    return {};
}

QString escaped(QString text)
{
    return text.replace(u'&', QStringLiteral("&&"));
}

class DriveButton final : public QToolButton
{
public:
    explicit DriveButton(QWidget *parent) : QToolButton(parent)
    {
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        setCheckable(true);
    }

    QSize minimumSizeHint() const override
    {
        return {fontMetrics().horizontalAdvance(QStringLiteral("W:")) + 14, sizeHint().height()};
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QStyleOptionToolButton option;
        initStyleOption(&option);
        const QString label = accessibleName();
        const int available = width() - 12;
        if (fontMetrics().horizontalAdvance(label) > available) {
            const auto shortened = fontMetrics().elidedText(label, Qt::ElideRight, available);
            option.text = escaped(shortened.size() > 3 ? shortened : label.left(2));
        }
        QStylePainter(this).drawComplexControl(QStyle::CC_ToolButton, option);
    }
};

}

DriveBar::DriveBar(QWidget *parent) : QWidget(parent), row_(new QHBoxLayout(this))
{
    row_->setContentsMargins(0, 0, 0, 0);
    row_->setSpacing(2);
    row_->addStretch();
    refresh();
    auto *poll = new QTimer(this);
    connect(poll, &QTimer::timeout, this, &DriveBar::refresh);
    poll->start(2000);
    auto *labels = new QTimer(this);
    connect(labels, &QTimer::timeout, this, [this] {
        for (const auto &path : drives_)
            requestLabel(path, buttons_.value(path));
    });
    labels->start(30000);
}

void DriveBar::requestLabel(const QString &path, QToolButton *button)
{
    if (button->property("loadingLabel").toBool())
        return;
    button->setProperty("loadingLabel", true);
    startTask<QString>(button, {}, [path](const auto &) { return driveName(path); },
        [button, path](const QString &name) {
            button->setProperty("loadingLabel", false);
            const QString letter = path.size() == 3 && path[1] == u':' ? path.left(2) : QDir::toNativeSeparators(path);
            const QString label = name.isEmpty() ? letter : letter + u' ' + name;
            button->setAccessibleName(label);
            button->setText(escaped(label));
            button->setToolTip(label);
        });
}

void DriveBar::refresh()
{
    QStringList paths;
    for (const QFileInfo &drive : QDir::drives())
        paths.append(drive.absoluteFilePath());
    if (paths == drives_)
        return;
    for (auto *button : std::as_const(buttons_)) {
        row_->removeWidget(button);
        button->hide();
        button->deleteLater();
    }
    buttons_.clear();
    drives_ = paths;
    for (const auto &path : drives_) {
        auto *button = new DriveButton(this);
        const auto letter = path.size() == 3 && path[1] == u':' ? path.left(2) : QDir::toNativeSeparators(path);
        button->setText(letter);
        button->setAccessibleName(letter);
        row_->insertWidget(row_->count() - 1, button);
        buttons_.insert(path, button);
        connect(button, &QToolButton::clicked, this, [this, path] {
            emit driveRequested(path);
            updateButtons();
        });
        requestLabel(path, button);
    }
    updateButtons();
}

void DriveBar::setDirectory(const QString &directory)
{
    directory_ = directory;
    updateButtons();
}

void DriveBar::updateButtons()
{
    for (const auto &path : drives_)
        buttons_.value(path)->setChecked(directory_.startsWith(path, Qt::CaseInsensitive));
}

void DriveBar::showMenu()
{
    refresh();
    QMenu menu(QStringLiteral("Select drive"), this);
    for (const auto &path : drives_) {
        const auto *button = buttons_.value(path);
        auto label = button->text();
        if (path.size() == 3 && path[1] == u':')
            label.prepend(u'&');
        auto *action = menu.addAction(label);
        action->setCheckable(true);
        action->setChecked(button->isChecked());
        connect(action, &QAction::triggered, this, [this, path] { emit driveRequested(path); });
    }
    menu.exec(mapToGlobal(QPoint(0, height())));
}
