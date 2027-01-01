#pragma once

#include <QObject>
#include <QFutureWatcher>
#include <QProcess>
#include <QSet>

struct LinuxVolume
{
    QString device;
    QString mount;
    QString label;
    bool removable;

    bool operator==(const LinuxVolume &other) const
    {
        return device == other.device && mount == other.mount && label == other.label
            && removable == other.removable;
    }
};

class LinuxVolumes final : public QObject
{
    Q_OBJECT
public:
    static LinuxVolumes &instance();
    const QList<LinuxVolume> &volumes() const { return volumes_; }
    void mount(const LinuxVolume &volume, QWidget *owner);
    void unmount(const LinuxVolume &volume, QWidget *owner);
    void scanServers();

signals:
    void changed();
    void mounted(QWidget *owner, const QString &path);

private:
    LinuxVolumes();
    void scan();
    void update();
    void runUDisks(const LinuxVolume &volume, QWidget *owner, bool mounting);
    QSet<QString> pending_;
    QProcess scan_;
    QFutureWatcher<QStringList> serverScan_;
    QList<LinuxVolume> blockVolumes_{{{}, "/", "/", false}};
    QStringList servers_;
    QList<LinuxVolume> volumes_ = blockVolumes_;
};
