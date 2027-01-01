#include "LinuxVolumes.h"

#include "LinuxNetwork.h"

#include <QApplication>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QtConcurrentRun>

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
            const QString type = disk["parttype"].toString().toLower();
            // Skip Windows recovery and EFI system partitions even when they have a filesystem.
            if (type == "de94bba4-06d1-4d40-a16a-bfd50179d6ac" || type == "0x27"
                || type == "c12a7328-f81f-11d2-ba4b-00a0c93ec93b" || type == "0xef"
                || fs.isEmpty() || fs == "swap" || fs == "crypto_LUKS" || fs.endsWith("_member")
                || (disk["type"] != "part" && disk["type"] != "disk" && !external))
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
        blockVolumes_ = readVolumes(devices.toArray());
        update();
    });
    connect(&serverScan_, &QFutureWatcherBase::finished, this, [this] {
        servers_ = serverScan_.result();
        update();
    });
    auto *timer = new QTimer(this);
    connect(timer, &QTimer::timeout, this, &LinuxVolumes::scan);
    timer->start(2000);
    scan();
}

void LinuxVolumes::update()
{
    auto next = blockVolumes_;
    for (const auto &server : std::as_const(servers_)) {
        const QString path = QStringLiteral("//") + server;
        next.append({path, path, server, false});
    }
    if (next != volumes_) {
        volumes_ = next;
        emit changed();
    }
}

void LinuxVolumes::scanServers()
{
    if (!serverScan_.isRunning())
        serverScan_.setFuture(QtConcurrent::run(LinuxNetwork::connectedServers));
}

void LinuxVolumes::scan()
{
    scanServers();
    if (scan_.state() == QProcess::NotRunning)
        scan_.start("lsblk", {"-Jlp", "-o", "NAME,TYPE,RM,HOTPLUG,LABEL,FSTYPE,MOUNTPOINT,PKNAME,TRAN,PARTTYPE", "-e", "7"});
}

void LinuxVolumes::mount(const LinuxVolume &volume, QWidget *owner)
{
    if (volume.mount.isEmpty())
        runUDisks(volume, owner, true);
}

void LinuxVolumes::unmount(const LinuxVolume &volume, QWidget *owner)
{
    if (volume.removable && !volume.mount.isEmpty() && volume.mount != "/")
        runUDisks(volume, owner, false);
}

void LinuxVolumes::runUDisks(const LinuxVolume &volume, QWidget *owner, bool mounting)
{
    if (!volumes_.contains(volume) || pending_.contains(volume.device))
        return;
    pending_.insert(volume.device);
    auto *process = new QProcess(this);
    const auto finish = [this, process, volume, mounting, window = QPointer<QWidget>(owner)](bool success) {
        if (success && mounting && window) {
            // Resolve the actual path from the shared scan, independent of UDisks output language.
            const auto open = [this, process, volume, window] {
                for (const auto &item : volumes_) {
                    if (item.device == volume.device && !item.mount.isEmpty()) {
                        pending_.remove(volume.device);
                        process->deleteLater();
                        if (window)
                            emit mounted(window, item.mount);
                        return true;
                    }
                }
                return false;
            };
            if (!open()) {
                connect(this, &LinuxVolumes::changed, process, open);
                QTimer::singleShot(6000, process, [this, process, volume, window] {
                    pending_.remove(volume.device);
                    process->deleteLater();
                    if (window)
                        QMessageBox::warning(window, "Mount failed", "Could not locate the mounted volume.");
                });
                scan();
            }
            return;
        }
        pending_.remove(volume.device);
        process->deleteLater();
        scan();
        if (!success && window) {
            QString reason = QString::fromLocal8Bit(process->readAllStandardError()).trimmed();
            if (reason.isEmpty())
                reason = process->errorString();
            QMessageBox::warning(window, mounting ? "Mount failed" : "Unmount failed", reason);
        }
    };
    connect(process, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart)
            finish(false);
    });
    connect(process, &QProcess::finished, this, [finish](int code, QProcess::ExitStatus status) {
        finish(!code && status == QProcess::NormalExit);
    });
    process->start("udisksctl", {mounting ? "mount" : "unmount", "--block-device", volume.device});
}
