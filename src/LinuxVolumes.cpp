#include "LinuxVolumes.h"

#include <QApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPointer>
#include <QSet>
#include <QTimer>

namespace {

QList<LinuxVolume> readVolumes(const QJsonArray &devices)
{
    QSet<QString> removable;
    for (const auto &value : devices) {
        const auto disk = value.toObject();
        const QString name = disk["name"].toString();
        if (disk["rm"].toBool() || disk["hotplug"].toBool() || disk["tran"] == "usb"
            || name.startsWith("/dev/mmcblk"))
            removable.insert(name);
    }

    QList<LinuxVolume> result{{{}, "/", "/", false}};
    QSet<QString> seen;
    for (const auto &value : devices) {
        const auto disk = value.toObject();
        const QString device = disk["name"].toString();
        const QString mount = disk["mountpoint"].toString();
        const QString fs = disk["fstype"].toString();
        const bool external = removable.contains(device) || removable.contains(disk["pkname"].toString());
        if (!device.startsWith("/dev/") || seen.contains(device) || mount == "/" || disk["type"] == "loop"
            || fs == "squashfs" || mount.startsWith("/snap/") || mount.startsWith("/var/lib/snapd/snap/")
            || mount == "/boot" || mount == "/boot/efi" || mount == "/efi")
            continue;
        if (mount.isEmpty()) {
            if (!external || fs.isEmpty() || fs == "swap" || fs == "crypto_LUKS")
                continue;
        } else if (!mount.startsWith('/')) {
            continue;
        }
        seen.insert(device);
        QString label = disk["label"].toString();
        if (label.isEmpty())
            label = QFileInfo(device).fileName();
        result.append({device, mount, label, external});
    }
    return result;
}

}

LinuxVolumes &LinuxVolumes::instance()
{
    static auto *monitor = new LinuxVolumes;
    return *monitor;
}

LinuxVolumes::LinuxVolumes() : QObject(qApp)
{
    connect(&scan_, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        if (code || status != QProcess::NormalExit)
            return;
        const QJsonValue devices = QJsonDocument::fromJson(scan_.readAllStandardOutput()).object()["blockdevices"];
        if (!devices.isArray())
            return;
        const auto next = readVolumes(devices.toArray());
        if (next != volumes_) {
            volumes_ = next;
            emit changed();
        }
    });
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &LinuxVolumes::scan);
    timer->start(2000);
    scan();
}

void LinuxVolumes::scan()
{
    if (scan_.state() == QProcess::NotRunning)
        scan_.start("lsblk", {"-Jlp", "-o", "NAME,TYPE,RM,HOTPLUG,LABEL,FSTYPE,MOUNTPOINT,PKNAME,TRAN", "-e", "7"});
}

void LinuxVolumes::unmount(const LinuxVolume &volume, QWidget *owner)
{
    if (!volume.removable || volume.mount.isEmpty() || volume.mount == "/" || !volumes_.contains(volume))
        return;
    auto *process = new QProcess(this);
    const auto finish = [this, process, window = QPointer<QWidget>(owner)](bool success) {
        process->deleteLater();
        scan();
        if (!success && window) {
            QString reason = QString::fromLocal8Bit(process->readAllStandardError()).trimmed();
            if (reason.isEmpty())
                reason = process->errorString();
            QMessageBox::warning(window, "Unmount failed", reason);
        }
    };
    connect(process, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish(false);
    });
    connect(process, &QProcess::finished, this, [finish](int code, QProcess::ExitStatus status) {
        finish(!code && status == QProcess::NormalExit);
    });
    process->start("udisksctl", {"unmount", "--block-device", volume.device});
}
