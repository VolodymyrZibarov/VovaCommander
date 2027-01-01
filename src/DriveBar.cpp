#include "DriveBar.h"

#include "AppColors.h"
#include "NetworkTask.h"
#ifdef Q_OS_LINUX
#include "LinuxNetwork.h"
#include "LinuxVolumes.h"
#endif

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
        QStylePainter painter(this);
        if (!isChecked() || !isEnabled()) {
            painter.drawComplexControl(QStyle::CC_ToolButton, option);
            return;
        }

        // Keep the native size hint and label layout when the current drive changes.
        painter.setPen(Qt::NoPen);
        painter.setBrush(iconOrange);
        painter.drawRoundedRect(option.rect, 2, 2);
        option.palette.setColor(QPalette::ButtonText, Qt::white);
        painter.drawControl(QStyle::CE_ToolButtonLabel, option);
        if (hasFocus()) {
            QStyleOptionFocusRect focus;
            focus.initFrom(this);
            focus.rect = rect().adjusted(2, 2, -2, -2);
            focus.backgroundColor = iconOrange;
            painter.drawPrimitive(QStyle::PE_FrameFocusRect, focus);
        }
    }
};

}

DriveBar::DriveBar(QWidget *parent) : QWidget(parent), row_(new QHBoxLayout(this))
{
    row_->setContentsMargins(0, 0, 0, 0);
    row_->setSpacing(2);
#ifdef Q_OS_LINUX
    auto *home = new DriveButton(this);
    home->setCheckable(false);
    home->setText("~");
    home->setAccessibleName("~");
    home->setToolTip(QDir::homePath());
    connect(home, &QToolButton::clicked, this, &DriveBar::homeRequested);
    row_->addWidget(home);
#endif
    row_->addStretch();
    refresh();
#ifdef Q_OS_LINUX
    connect(&LinuxVolumes::instance(), &LinuxVolumes::mounted, this,
            [this](QWidget *owner, const QString &path) {
        if (owner == this)
            emit driveRequested(path);
    });
    connect(&LinuxVolumes::instance(), &LinuxVolumes::changed, this, &DriveBar::refresh);
#else
    auto *poll = new QTimer(this);
    connect(poll, &QTimer::timeout, this, &DriveBar::refresh);
    poll->start(2000);
    auto *labels = new QTimer(this);
    connect(labels, &QTimer::timeout, this, [this] {
        for (const auto &path : drives_)
            requestLabel(path, buttons_.value(path));
    });
    labels->start(30000);
#endif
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
#ifdef Q_OS_LINUX
    const auto &volumes = LinuxVolumes::instance().volumes();
    QStringList paths;
    for (const auto &volume : volumes)
        paths.append(volume.device);
#else
    QStringList paths;
    for (const QFileInfo &drive : QDir::drives())
        paths.append(drive.absoluteFilePath());
    if (paths == drives_)
        return;
#endif
    for (auto *button : std::as_const(buttons_)) {
        row_->removeWidget(button);
        button->hide();
        button->deleteLater();
    }
    buttons_.clear();
    drives_ = paths;
    for (const auto &path : drives_) {
        auto *button = new DriveButton(this);
#ifdef Q_OS_LINUX
        const auto volume = volumes.at(buttons_.size());
        button->setText(escaped(volume.label));
        button->setAccessibleName(volume.label);
        button->setToolTip(volume.device.isEmpty() ? "/" : isNetworkContainer(volume.device) ? volume.device : volume.device + "  "
            + (volume.mount.isEmpty() ? "Unmounted" : volume.mount));
        if (volume.mount.isEmpty()) {
            button->setCheckable(false);
            connect(button, &QToolButton::clicked, this, [this, volume] {
                LinuxVolumes::instance().mount(volume, this);
            });
        }
        if (volume.removable && !volume.mount.isEmpty()) {
            button->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(button, &QWidget::customContextMenuRequested, this, [this, button, volume](QPoint pos) {
                QMenu menu(this);
                auto *action = menu.addAction("Unmount");
                if (menu.exec(button->mapToGlobal(pos)) == action)
                    LinuxVolumes::instance().unmount(volume, this);
            });
        }
        const QString destination = volume.mount;
#else
        const QString destination = path;
        const auto letter = path.size() == 3 && path[1] == u':' ? path.left(2) : QDir::toNativeSeparators(path);
        button->setText(letter);
        button->setAccessibleName(letter);
        requestLabel(path, button);
#endif
        button->setProperty("mount", destination);
        row_->insertWidget(row_->count() - 1, button);
        buttons_.insert(path, button);
        if (destination.isEmpty())
            continue;
        connect(button, &QToolButton::clicked, this, [this, destination] {
            emit driveRequested(destination);
            updateButtons();
        });
    }
    updateButtons();
}

void DriveBar::setDirectory(const QString &directory)
{
    directory_ = directory;
    updateButtons();
}

#ifdef Q_OS_LINUX
QString DriveBar::mountForPath(const QString &path)
{
    if (!path.startsWith('/'))
        return {};
    if (path.startsWith("//"))
        return path.section('/', 0, 2);
    if (const auto share = LinuxNetwork::shareForPath(path); !share.server.isEmpty())
        return "//" + share.server;
    QString best = "/";
    for (const auto &volume : LinuxVolumes::instance().volumes()) {
        if (volume.mount.size() > best.size() && (path == volume.mount || path.startsWith(volume.mount + '/')))
            best = volume.mount;
    }
    return best;
}
#endif

void DriveBar::updateButtons()
{
#ifdef Q_OS_LINUX
    const QString current = mountForPath(directory_);
    for (auto *button : std::as_const(buttons_))
        button->setChecked(button->isEnabled() && button->property("mount").toString() == current);
#else
    for (const auto &path : drives_)
        buttons_.value(path)->setChecked(directory_.startsWith(path, Qt::CaseInsensitive));
#endif
}

void DriveBar::showMenu()
{
#ifndef Q_OS_LINUX
    refresh();
#endif
    QMenu menu(QStringLiteral("Select drive"), this);
    for (const auto &path : drives_) {
        auto *button = buttons_.value(path);
        auto label = button->text();
        if (path.size() == 3 && path[1] == u':')
            label.prepend(u'&');
        auto *action = menu.addAction(label);
        action->setCheckable(true);
        action->setChecked(button->isChecked());
        action->setEnabled(button->isEnabled());
        action->setToolTip(button->toolTip());
        connect(action, &QAction::triggered, button, &QToolButton::click);
    }
    menu.exec(mapToGlobal(QPoint(0, height())));
}
