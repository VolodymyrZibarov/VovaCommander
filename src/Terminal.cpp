#include "Terminal.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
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

QString windowsCommandProcessor()
{
    const QDir windows(qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows")));
    return qEnvironmentVariable("ComSpec", windows.filePath(QStringLiteral("System32/cmd.exe")));
}

bool openCommandPrompt(const QString &path, const QString &arguments = {})
{
    QProcess prompt;
    prompt.setProgram(windowsCommandProcessor());
    prompt.setNativeArguments(QStringLiteral("/d ") + arguments);
    prompt.setWorkingDirectory(path);
    prompt.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags = (args->flags & ~CREATE_NO_WINDOW) | CREATE_NEW_CONSOLE;
        args->startupInfo->dwFlags &= ~STARTF_USESTDHANDLES;
    });
    if (path.startsWith(QStringLiteral("\\\\"))) {
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("VOVACOMMANDER_TERMINAL_DIRECTORY"), path);
        prompt.setProcessEnvironment(environment);
        prompt.setWorkingDirectory(QDir::toNativeSeparators(QDir::rootPath()));
        if (arguments.trimmed().isEmpty())
            prompt.setNativeArguments(QStringLiteral("/d /v:off /k pushd \"%VOVACOMMANDER_TERMINAL_DIRECTORY%\""));
        else
            return false;
    }
    return prompt.startDetached();
}

}
#endif

bool openTerminal(const QString &directory, const QString &program)
{
    if (!program.isEmpty()) {
        QProcess terminal;
        terminal.setProgram(program);
        terminal.setWorkingDirectory(QDir::toNativeSeparators(directory));
#ifdef Q_OS_WIN
        terminal.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
            args->flags = (args->flags & ~CREATE_NO_WINDOW) | CREATE_NEW_CONSOLE;
            args->startupInfo->dwFlags &= ~STARTF_USESTDHANDLES;
        });
#endif
        return terminal.startDetached();
    }
#ifdef Q_OS_WIN
    const QString path = QDir::toNativeSeparators(directory);
    const QString bash = gitBash();
    return (!bash.isEmpty() && QProcess::startDetached(bash, {QStringLiteral("--cd=") + path}, path))
        || openCommandPrompt(path);
#else
    for (const QString &name : {QStringLiteral("xdg-terminal-exec"), QStringLiteral("x-terminal-emulator")}) {
        const QString program = QStandardPaths::findExecutable(name);
        if (!program.isEmpty() && QProcess::startDetached(program, {}, directory))
            return true;
    }
    return false;
#endif
}

bool startShellCommand(const QString &command, const QString &directory)
{
    QProcess shell;
    shell.setWorkingDirectory(directory);
    shell.setStandardInputFile(QProcess::nullDevice());
    shell.setStandardOutputFile(QProcess::nullDevice());
    shell.setStandardErrorFile(QProcess::nullDevice());
#ifdef Q_OS_WIN
    static const QRegularExpression cmd(
        QStringLiteral(R"(^(?:cmd(?:\.exe)?|"cmd(?:\.exe)?")(?:\s|$))"),
        QRegularExpression::CaseInsensitiveOption);
    const QString trimmed = command.trimmed();
    const auto match = cmd.match(trimmed);
    const QString path = QDir::toNativeSeparators(directory);
    if (match.hasMatch())
        return openCommandPrompt(path, trimmed.mid(match.capturedEnd()).trimmed());
    if (path.startsWith(QStringLiteral("\\\\")))
        return false;

    shell.setWorkingDirectory(path);
    shell.setProgram(windowsCommandProcessor());
    shell.setNativeArguments(QStringLiteral("/d /s /c \"") + command + u'"');
    shell.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags |= CREATE_NO_WINDOW;
    });
#else
    shell.setProgram(QStringLiteral("/bin/sh"));
    shell.setArguments({QStringLiteral("-c"), command});
#endif
    return shell.startDetached();
}
