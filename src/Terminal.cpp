#include "Terminal.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>

#ifdef Q_OS_WIN
#include <qt_windows.h>

namespace {

QString gitBash()
{
    const QString name = QStringLiteral("git-bash.exe");
    const QString onPath = QStandardPaths::findExecutable(name);
    if (!onPath.isEmpty())
        return onPath;

    for (const QString &hive : {QStringLiteral("HKEY_CURRENT_USER"), QStringLiteral("HKEY_LOCAL_MACHINE")}) {
        const QSettings installation(hive + QStringLiteral("\\SOFTWARE\\GitForWindows"), QSettings::NativeFormat);
        const QString root = installation.value(QStringLiteral("InstallPath")).toString();
        if (!root.isEmpty()) {
            const QString candidate = QDir(root).filePath(name);
            if (QFileInfo(candidate).isFile())
                return candidate;
        }
    }

    const QString git = QStandardPaths::findExecutable(QStringLiteral("git.exe"));
    if (!git.isEmpty()) {
        QDir gitDirectory = QFileInfo(git).absoluteDir();
        if (gitDirectory.cdUp()) {
            const QString candidate = gitDirectory.filePath(name);
            if (QFileInfo(candidate).isFile())
                return candidate;
        }
    }

    const QStringList installDirectories{
        qEnvironmentVariable("ProgramFiles"),
        qEnvironmentVariable("ProgramFiles(x86)"),
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/Programs")
    };
    for (const QString &root : installDirectories) {
        if (!root.isEmpty()) {
            const QString candidate = QDir(root).filePath(QStringLiteral("Git/") + name);
            if (QFileInfo(candidate).isFile())
                return candidate;
        }
    }
    return {};
}

}

QString windowsCommandProcessor()
{
    const QDir windows(qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows")));
    return qEnvironmentVariable("ComSpec", windows.filePath(QStringLiteral("System32/cmd.exe")));
}
#endif

bool openTerminal(const QString &directory)
{
#ifdef Q_OS_WIN
    const QString path = QDir::toNativeSeparators(directory);
    const QString bash = gitBash();
    if (!bash.isEmpty() && QProcess::startDetached(bash, {QStringLiteral("--cd=") + path}, path))
        return true;

    QProcess prompt;
    prompt.setProgram(windowsCommandProcessor());
    prompt.setArguments({QStringLiteral("/d")});
    prompt.setWorkingDirectory(path);
    prompt.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags = (args->flags & ~CREATE_NO_WINDOW) | CREATE_NEW_CONSOLE;
        args->startupInfo->dwFlags &= ~STARTF_USESTDHANDLES;
    });
    if (path.startsWith(QStringLiteral("\\\\"))) {
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("VOVACOMMANDER_TERMINAL_DIRECTORY"), path);
        prompt.setProcessEnvironment(environment);
        prompt.setArguments({});
        prompt.setWorkingDirectory(QDir::toNativeSeparators(QDir::rootPath()));
        prompt.setNativeArguments(QStringLiteral("/d /v:off /k pushd \"%VOVACOMMANDER_TERMINAL_DIRECTORY%\""));
    }
    return prompt.startDetached();
#else
    for (const QString &name : {QStringLiteral("xdg-terminal-exec"), QStringLiteral("x-terminal-emulator")}) {
        const QString program = QStandardPaths::findExecutable(name);
        if (!program.isEmpty() && QProcess::startDetached(program, {}, directory))
            return true;
    }
    return false;
#endif
}
