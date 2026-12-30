#pragma once

#include <QObject>
#include <functional>

// One non-recursive watch, including writes to files already in the directory.
class DirectoryWatch final : public QObject
{
public:
    DirectoryWatch(const QString &path, QObject *parent, std::function<void()> changed);
    ~DirectoryWatch() override;
    bool active() const;

private:
#ifdef Q_OS_LINUX
    int descriptor_ = -1;
#elif defined(Q_OS_WIN)
    void *handle_ = nullptr;
#endif
};
