#pragma once

#include <QObject>
#include <QProcess>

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
    void unmount(const LinuxVolume &volume, QWidget *owner);

signals:
    void changed();

private:
    LinuxVolumes();
    void scan();
    QProcess scan_;
    QList<LinuxVolume> volumes_{{{}, "/", "/", false}};
};
